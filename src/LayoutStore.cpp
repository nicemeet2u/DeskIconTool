#include "LayoutStore.h"

#include <shlobj.h>
#include <knownfolders.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {

std::string ToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring FromUtf8(const std::string& text) {
    if (text.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), size);
    return result;
}

std::wstring ColorText(COLORREF color) {
    wchar_t buffer[8];
    swprintf_s(buffer, L"#%02X%02X%02X", GetRValue(color), GetGValue(color), GetBValue(color));
    return buffer;
}

COLORREF ParseColor(const std::wstring& text, COLORREF fallback) {
    if (text.size() != 7 || text[0] != L'#') return fallback;
    wchar_t* end = nullptr;
    unsigned long value = wcstoul(text.c_str() + 1, &end, 16);
    if (!end || *end != L'\0' || value > 0xFFFFFF) return fallback;
    return RGB((value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF);
}

const wchar_t* ViewModeKey(CellViewMode mode) {
    switch (mode) {
    case CellViewMode::LargeIcon: return L"largeIcon";
    case CellViewMode::MediumIcon: return L"mediumIcon";
    case CellViewMode::List: return L"list";
    case CellViewMode::Details: return L"details";
    case CellViewMode::SmallIcon:
    default: return L"smallIcon";
    }
}

CellViewMode ParseViewMode(const std::wstring& text) {
    if (text == L"largeIcon") return CellViewMode::LargeIcon;
    if (text == L"mediumIcon") return CellViewMode::MediumIcon;
    if (text == L"list") return CellViewMode::List;
    if (text == L"details") return CellViewMode::Details;
    return CellViewMode::SmallIcon;
}

const wchar_t* SortModeKey(CellSortMode mode) {
    switch (mode) {
    case CellSortMode::ModifiedDate: return L"modifiedDate";
    case CellSortMode::Type: return L"type";
    case CellSortMode::Size: return L"size";
    case CellSortMode::Name:
    default: return L"name";
    }
}

CellSortMode ParseSortMode(const std::wstring& text) {
    if (text == L"modifiedDate") return CellSortMode::ModifiedDate;
    if (text == L"type") return CellSortMode::Type;
    if (text == L"size") return CellSortMode::Size;
    return CellSortMode::Name;
}

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::wstring string;
    std::vector<Json> array;
    std::map<std::wstring, Json> object;

    static Json Object() {
        Json value;
        value.type = Type::Object;
        return value;
    }

    static Json Array() {
        Json value;
        value.type = Type::Array;
        return value;
    }

    static Json String(std::wstring text) {
        Json value;
        value.type = Type::String;
        value.string = std::move(text);
        return value;
    }

    static Json Bool(bool boolean) {
        Json value;
        value.type = Type::Bool;
        value.boolean = boolean;
        return value;
    }

    static Json Number(double number) {
        Json value;
        value.type = Type::Number;
        value.number = number;
        return value;
    }

    const Json* Get(const std::wstring& key) const {
        if (type != Type::Object) return nullptr;
        auto it = object.find(key);
        return it == object.end() ? nullptr : &it->second;
    }

    std::wstring AsString(std::wstring fallback = L"") const {
        return type == Type::String ? string : fallback;
    }

    bool AsBool(bool fallback = false) const {
        return type == Type::Bool ? boolean : fallback;
    }

    int AsInt(int fallback = 0) const {
        return type == Type::Number ? static_cast<int>(number) : fallback;
    }

    std::wstring GetString(const std::wstring& key, const std::wstring& fallback = L"") const {
        const Json* value = Get(key);
        return value ? value->AsString(fallback) : fallback;
    }

    bool GetBool(const std::wstring& key, bool fallback = false) const {
        const Json* value = Get(key);
        return value ? value->AsBool(fallback) : fallback;
    }

    int GetInt(const std::wstring& key, int fallback = 0) const {
        const Json* value = Get(key);
        return value ? value->AsInt(fallback) : fallback;
    }

    static Json Parse(const std::wstring& text) {
        Parser parser(text);
        Json result = parser.ParseValue();
        parser.SkipSpace();
        if (!parser.Ok() || parser.Position() != text.size()) throw std::runtime_error("invalid json");
        return result;
    }

    std::wstring Dump() const {
        std::wostringstream out;
        WriteJson(out, 0);
        return out.str();
    }

private:
    class Parser {
    public:
        explicit Parser(const std::wstring& text) : text_(text) {}

        Json ParseValue() {
            SkipSpace();
            if (position_ >= text_.size()) throw std::runtime_error("unexpected end");
            wchar_t c = text_[position_];
            if (c == L'{') return ParseObject();
            if (c == L'[') return ParseArray();
            if (c == L'"') return String(ParseString());
            if (c == L't') return ParseLiteral(L"true", Bool(true));
            if (c == L'f') return ParseLiteral(L"false", Bool(false));
            if (c == L'n') return ParseLiteral(L"null", Json{});
            return ParseNumber();
        }

        void SkipSpace() {
            while (position_ < text_.size()) {
                wchar_t c = text_[position_];
                if (c != L' ' && c != L'\t' && c != L'\r' && c != L'\n') break;
                ++position_;
            }
        }

        bool Ok() const { return ok_; }
        size_t Position() const { return position_; }

    private:
        const std::wstring& text_;
        size_t position_ = 0;
        bool ok_ = true;

        [[noreturn]] void Fail() {
            ok_ = false;
            throw std::runtime_error("invalid json");
        }

        Json ParseLiteral(const wchar_t* literal, Json value) {
            size_t length = wcslen(literal);
            if (text_.compare(position_, length, literal) != 0) Fail();
            position_ += length;
            return value;
        }

        Json ParseObject() {
            Json result = Object();
            ++position_;
            SkipSpace();
            if (position_ < text_.size() && text_[position_] == L'}') {
                ++position_;
                return result;
            }
            while (true) {
                SkipSpace();
                if (position_ >= text_.size() || text_[position_] != L'"') Fail();
                std::wstring key = ParseString();
                SkipSpace();
                if (position_ >= text_.size() || text_[position_] != L':') Fail();
                ++position_;
                result.object[key] = ParseValue();
                SkipSpace();
                if (position_ >= text_.size()) Fail();
                wchar_t separator = text_[position_++];
                if (separator == L'}') break;
                if (separator != L',') Fail();
            }
            return result;
        }

        Json ParseArray() {
            Json result = Array();
            ++position_;
            SkipSpace();
            if (position_ < text_.size() && text_[position_] == L']') {
                ++position_;
                return result;
            }
            while (true) {
                result.array.push_back(ParseValue());
                SkipSpace();
                if (position_ >= text_.size()) Fail();
                wchar_t separator = text_[position_++];
                if (separator == L']') break;
                if (separator != L',') Fail();
            }
            return result;
        }

        std::wstring ParseString() {
            ++position_;
            std::wstring result;
            while (position_ < text_.size()) {
                wchar_t c = text_[position_++];
                if (c == L'"') return result;
                if (c < 0x20) Fail();
                if (c != L'\\') {
                    result.push_back(c);
                    continue;
                }
                if (position_ >= text_.size()) Fail();
                wchar_t escaped = text_[position_++];
                switch (escaped) {
                case L'"': result.push_back(L'"'); break;
                case L'\\': result.push_back(L'\\'); break;
                case L'/': result.push_back(L'/'); break;
                case L'b': result.push_back(L'\b'); break;
                case L'f': result.push_back(L'\f'); break;
                case L'n': result.push_back(L'\n'); break;
                case L'r': result.push_back(L'\r'); break;
                case L't': result.push_back(L'\t'); break;
                case L'u': {
                    unsigned int code = ParseHex4();
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        if (position_ + 1 >= text_.size() || text_[position_] != L'\\' || text_[position_ + 1] != L'u') Fail();
                        position_ += 2;
                        unsigned int low = ParseHex4();
                        if (low < 0xDC00 || low > 0xDFFF) Fail();
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    }
                    result.push_back(static_cast<wchar_t>(code));
                    break;
                }
                default: Fail();
                }
            }
            Fail();
        }

        unsigned int ParseHex4() {
            if (position_ + 4 > text_.size()) Fail();
            unsigned int value = 0;
            for (int i = 0; i < 4; ++i) {
                wchar_t c = text_[position_++];
                value <<= 4;
                if (c >= L'0' && c <= L'9') value += c - L'0';
                else if (c >= L'a' && c <= L'f') value += c - L'a' + 10;
                else if (c >= L'A' && c <= L'F') value += c - L'A' + 10;
                else Fail();
            }
            return value;
        }

        Json ParseNumber() {
            size_t start = position_;
            if (text_[position_] == L'-') ++position_;
            if (position_ >= text_.size()) Fail();
            if (text_[position_] == L'0') {
                ++position_;
            } else {
                if (text_[position_] < L'1' || text_[position_] > L'9') Fail();
                while (position_ < text_.size() && text_[position_] >= L'0' && text_[position_] <= L'9') ++position_;
            }
            if (position_ < text_.size() && text_[position_] == L'.') {
                ++position_;
                if (position_ >= text_.size() || text_[position_] < L'0' || text_[position_] > L'9') Fail();
                while (position_ < text_.size() && text_[position_] >= L'0' && text_[position_] <= L'9') ++position_;
            }
            if (position_ < text_.size() && (text_[position_] == L'e' || text_[position_] == L'E')) {
                ++position_;
                if (position_ < text_.size() && (text_[position_] == L'+' || text_[position_] == L'-')) ++position_;
                if (position_ >= text_.size() || text_[position_] < L'0' || text_[position_] > L'9') Fail();
                while (position_ < text_.size() && text_[position_] >= L'0' && text_[position_] <= L'9') ++position_;
            }
            std::wstring token = text_.substr(start, position_ - start);
            return Number(wcstod(token.c_str(), nullptr));
        }
    };

    static void WriteString(std::wostringstream& out, const std::wstring& text) {
        static const wchar_t* hex = L"0123456789abcdef";
        out << L'"';
        for (wchar_t c : text) {
            switch (c) {
            case L'"': out << L"\\\""; break;
            case L'\\': out << L"\\\\"; break;
            case L'\b': out << L"\\b"; break;
            case L'\f': out << L"\\f"; break;
            case L'\n': out << L"\\n"; break;
            case L'\r': out << L"\\r"; break;
            case L'\t': out << L"\\t"; break;
            default:
                if (c < 0x20) {
                    out << L"\\u00" << hex[(c >> 4) & 0xF] << hex[c & 0xF];
                } else {
                    out << c;
                }
            }
        }
        out << L'"';
    }

    void WriteJson(std::wostringstream& out, int indent) const {
        auto newline = [&](int level) {
            out << L'\n' << std::wstring(static_cast<size_t>(level * 2), L' ');
        };
        switch (type) {
        case Type::Null: out << L"null"; break;
        case Type::Bool: out << (boolean ? L"true" : L"false"); break;
        case Type::Number: out << number; break;
        case Type::String: WriteString(out, string); break;
        case Type::Array: {
            out << L'[';
            for (size_t i = 0; i < array.size(); ++i) {
                if (i) out << L',';
                newline(indent + 1);
                array[i].WriteJson(out, indent + 1);
            }
            if (!array.empty()) newline(indent);
            out << L']';
            break;
        }
        case Type::Object: {
            out << L'{';
            size_t index = 0;
            for (const auto& item : object) {
                if (index++) out << L',';
                newline(indent + 1);
                WriteString(out, item.first);
                out << L": ";
                item.second.WriteJson(out, indent + 1);
            }
            if (!object.empty()) newline(indent);
            out << L'}';
            break;
        }
        }
    }
};

std::wstring FileName(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring FolderName(const std::wstring& path) {
    std::wstring name = FileName(path);
    if (name.empty()) {
        name = path;
        while (!name.empty() && (name.back() == L'\\' || name.back() == L'/')) name.pop_back();
        size_t pos = name.find_last_of(L"\\/");
        name = pos == std::wstring::npos ? name : name.substr(pos + 1);
    }
    return name;
}

std::wstring SanitizeName(const std::wstring& name) {
    std::wstring result = name;
    for (wchar_t& c : result) {
        if (c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c < 0x20) c = L'_';
    }
    while (!result.empty() && result.back() == L'.') result.pop_back();
    while (!result.empty() && result.back() == L' ') result.pop_back();
    if (result.empty()) result = L"格子";
    return result;
}

bool PathExists(const std::wstring& path) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES;
}

std::wstring ErrorText(DWORD error) {
    LPWSTR buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring result = buffer ? buffer : L"未知错误";
    LocalFree(buffer);
    return result;
}

void NormalizeRect(RECT& rect) {
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    if (width < 220) width = 220;
    if (height < 170) height = 170;

    int virtualLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int virtualTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int virtualRight = virtualLeft + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int virtualBottom = virtualTop + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (width > virtualRight - virtualLeft) width = virtualRight - virtualLeft;
    if (height > virtualBottom - virtualTop) height = virtualBottom - virtualTop;

    RECT virtualRect{ virtualLeft, virtualTop, virtualRight, virtualBottom };
    RECT current{ rect.left, rect.top, rect.left + width, rect.top + height };
    if (IntersectRect(&current, &current, &virtualRect) == FALSE) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &current, 0);
        rect.left = current.left + 40;
        rect.top = current.top + 40;
    } else {
        if (rect.left < virtualLeft) rect.left = virtualLeft;
        if (rect.top < virtualTop) rect.top = virtualTop;
        if (rect.left + width > virtualRight) rect.left = virtualRight - width;
        if (rect.top + height > virtualBottom) rect.top = virtualBottom - height;
    }
    rect.right = rect.left + width;
    rect.bottom = rect.top + height;
}

} // namespace

LayoutStore::LayoutStore() {
    PWSTR desktop = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, KF_FLAG_CREATE, nullptr, &desktop))) {
        root_ = std::wstring(desktop) + L"\\格子";
        CoTaskMemFree(desktop);
    } else {
        root_ = L"C:\\格子";
    }
    layoutPath_ = root_ + L"\\layout.json";
    CreateDirectoryW(root_.c_str(), nullptr);
}

GridCell* LayoutStore::Find(const std::wstring& id) {
    for (auto& cell : cells_) if (cell.id == id) return &cell;
    return nullptr;
}

const GridCell* LayoutStore::Find(const std::wstring& id) const {
    for (const auto& cell : cells_) if (cell.id == id) return &cell;
    return nullptr;
}

std::wstring LayoutStore::NewId() {
    GUID id{};
    if (FAILED(CoCreateGuid(&id))) return std::to_wstring(GetTickCount64());
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        id.Data1, id.Data2, id.Data3, id.Data4[0], id.Data4[1], id.Data4[2],
        id.Data4[3], id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7]);
    return buffer;
}

bool LayoutStore::IsValidName(const std::wstring& name) {
    if (name.empty() || name == L"." || name == L"..") return false;
    for (wchar_t c : name) {
        if (c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c < 0x20) return false;
    }
    return true;
}

std::wstring LayoutStore::UniqueFolderName(const std::wstring& root, const std::wstring& name) {
    std::wstring base = SanitizeName(name);
    std::wstring candidate = root + L"\\" + base;
    if (!PathExists(candidate)) return candidate;
    for (int index = 2; index < 10000; ++index) {
        candidate = root + L"\\" + base + L" (" + std::to_wstring(index) + L")";
        if (!PathExists(candidate)) return candidate;
    }
    return root + L"\\" + base + L" (" + std::to_wstring(GetTickCount64()) + L")";
}

std::wstring LayoutStore::NextCellName(const std::wstring& base) const {
    std::wstring name = SanitizeName(base.empty() ? L"新格子" : base);
    for (int index = 0; index < 10000; ++index) {
        std::wstring candidate = index == 0 ? name : name + std::to_wstring(index);
        bool exists = PathExists(root_ + L"\\" + candidate);
        if (!exists) {
            for (const auto& cell : cells_) {
                if (CompareStringOrdinal(cell.name.c_str(), -1, candidate.c_str(), -1, TRUE) == CSTR_EQUAL) {
                    exists = true;
                    break;
                }
            }
        }
        if (!exists) return candidate;
    }
    return name + std::to_wstring(GetTickCount64());
}

bool LayoutStore::CreateCell(GridCell& cell, const std::wstring& parentId) {
    cell.id = NewId();
    cell.parentId = parentId;
    cell.folder = UniqueFolderName(root_, cell.name);
    int result = SHCreateDirectoryExW(nullptr, cell.folder.c_str(), nullptr);
    if (result != ERROR_SUCCESS && result != ERROR_ALREADY_EXISTS) return false;
    cells_.push_back(cell);
    return Save();
}

bool LayoutStore::RenameCell(const std::wstring& id, const std::wstring& newName, std::wstring& error) {
    GridCell* cell = Find(id);
    if (!cell || cell->locked || !IsValidName(newName)) {
        error = L"名称无效或格子已锁定。";
        return false;
    }
    std::wstring sanitized = SanitizeName(newName);
    std::wstring newFolder = cell->folder;
    if (FolderName(cell->folder) != sanitized) {
        newFolder = UniqueFolderName(root_, sanitized);
        if (!MoveFileExW(cell->folder.c_str(), newFolder.c_str(), MOVEFILE_WRITE_THROUGH)) {
            error = ErrorText(GetLastError());
            return false;
        }
    }
    cell->name = newName;
    cell->folder = newFolder;
    return Save();
}

bool LayoutStore::DeleteCells(const std::vector<std::wstring>& ids, bool removeEmptyFolders) {
    std::set<std::wstring> removing(ids.begin(), ids.end());
    if (removeEmptyFolders) {
        for (const auto& cell : cells_) {
            if (removing.count(cell.id)) RemoveDirectoryW(cell.folder.c_str());
        }
    }
    cells_.erase(std::remove_if(cells_.begin(), cells_.end(), [&](const GridCell& cell) {
        return removing.count(cell.id) != 0;
    }), cells_.end());
    return Save();
}

bool LayoutStore::Load() {
    cells_.clear();
    borderStart_ = RGB(255, 200, 222);
    borderEnd_ = RGB(246, 162, 198);
    borderStartTransparent_ = false;
    borderEndTransparent_ = false;
    std::ifstream stream(layoutPath_, std::ios::binary);
    if (!stream) {
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        GridCell cell;
        cell.name = L"收纳格 1";
        cell.rect = { work.left + (work.right - work.left - 420) / 2,
            work.top + (work.bottom - work.top - 300) / 2,
            work.left + (work.right - work.left + 420) / 2,
            work.top + (work.bottom - work.top + 300) / 2 };
        CreateCell(cell);
        return true;
    }

    std::string bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }

    try {
        Json root = Json::Parse(FromUtf8(bytes));
        borderStart_ = ParseColor(root.GetString(L"borderStart"), RGB(255, 200, 222));
        borderEnd_ = ParseColor(root.GetString(L"borderEnd"), RGB(246, 162, 198));
        borderStartTransparent_ = root.GetBool(L"borderStartTransparent", false);
        borderEndTransparent_ = root.GetBool(L"borderEndTransparent", false);
        const Json* array = root.Get(L"cells");
        if (!array || array->type != Json::Type::Array) throw std::runtime_error("invalid cells");
        std::set<std::wstring> ids;
        for (const Json& value : array->array) {
            GridCell cell;
            cell.id = value.GetString(L"id");
            cell.name = value.GetString(L"name", L"格子");
            cell.folder = value.GetString(L"folder");
            cell.locked = value.GetBool(L"locked");
            cell.parentId = value.GetString(L"parentId");
            cell.collapsed = value.GetBool(L"collapsed", true);
            cell.folded = value.GetBool(L"folded", false);
            cell.viewMode = ParseViewMode(value.GetString(L"viewMode"));
            cell.sortMode = ParseSortMode(value.GetString(L"sortMode"));
            cell.sortAscending = value.GetBool(L"sortAscending", true);
            cell.sidebarWidth = value.GetInt(L"sidebarWidth", 0);
            cell.rect.left = value.GetInt(L"x");
            cell.rect.top = value.GetInt(L"y");
            cell.rect.right = cell.rect.left + value.GetInt(L"width", 420);
            cell.rect.bottom = cell.rect.top + value.GetInt(L"height", 300);
            if (cell.id.empty() || !ids.insert(cell.id).second) cell.id = NewId();
            if (!IsValidName(cell.name)) cell.name = L"格子";
            if (cell.folder.empty()) cell.folder = UniqueFolderName(root_, cell.name);
            SHCreateDirectoryExW(nullptr, cell.folder.c_str(), nullptr);
            NormalizeRect(cell.rect);
            cells_.push_back(std::move(cell));
        }

        for (auto& cell : cells_) {
            if (!cell.parentId.empty() && (!Find(cell.parentId) || cell.parentId == cell.id)) cell.parentId.clear();
        }
        for (auto& cell : cells_) {
            std::set<std::wstring> seen;
            std::wstring current = cell.id;
            while (!current.empty() && seen.insert(current).second) {
                const GridCell* item = Find(current);
                current = item ? item->parentId : std::wstring{};
            }
            if (!current.empty()) cell.parentId.clear();
        }
    } catch (const std::exception&) {
        CopyFileW(layoutPath_.c_str(), (layoutPath_ + L".corrupt").c_str(), FALSE);
        cells_.clear();
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        GridCell cell;
        cell.name = L"收纳格 1";
        cell.rect = { work.left + 40, work.top + 40, work.left + 460, work.top + 340 };
        CreateCell(cell);
    }
    return true;
}

bool LayoutStore::Save() const {
    Json root = Json::Object();
    root.object[L"version"] = Json::Number(1);
    root.object[L"borderStart"] = Json::String(ColorText(borderStart_));
    root.object[L"borderEnd"] = Json::String(ColorText(borderEnd_));
    root.object[L"borderStartTransparent"] = Json::Bool(borderStartTransparent_);
    root.object[L"borderEndTransparent"] = Json::Bool(borderEndTransparent_);
    Json array = Json::Array();
    for (const auto& cell : cells_) {
        Json value = Json::Object();
        value.object[L"id"] = Json::String(cell.id);
        value.object[L"name"] = Json::String(cell.name);
        value.object[L"folder"] = Json::String(cell.folder);
        value.object[L"x"] = Json::Number(cell.rect.left);
        value.object[L"y"] = Json::Number(cell.rect.top);
        value.object[L"width"] = Json::Number(cell.rect.right - cell.rect.left);
        value.object[L"height"] = Json::Number(cell.rect.bottom - cell.rect.top);
        value.object[L"locked"] = Json::Bool(cell.locked);
        value.object[L"parentId"] = Json::String(cell.parentId);
        value.object[L"collapsed"] = Json::Bool(cell.collapsed);
        value.object[L"folded"] = Json::Bool(cell.folded);
        value.object[L"viewMode"] = Json::String(ViewModeKey(cell.viewMode));
        value.object[L"sortMode"] = Json::String(SortModeKey(cell.sortMode));
        value.object[L"sortAscending"] = Json::Bool(cell.sortAscending);
        if (cell.sidebarWidth > 0) value.object[L"sidebarWidth"] = Json::Number(cell.sidebarWidth);
        array.array.push_back(std::move(value));
    }
    root.object[L"cells"] = std::move(array);

    std::wstring temp = layoutPath_ + L".tmp";
    std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
    if (!stream) return false;
    std::string bytes = ToUtf8(root.Dump());
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    if (stream.fail()) {
        DeleteFileW(temp.c_str());
        return false;
    }
    if (MoveFileExW(temp.c_str(), layoutPath_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp.c_str());
    return false;
}
