#pragma once

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace renderCache {

template<class T>
bool readValues(std::istream& file, std::vector<T>& values)
{
    return static_cast<bool>(file.read(reinterpret_cast<char*>(values.data()), values.size() * sizeof(T)));
}

template<class T>
bool writeValues(std::ostream& file, const std::vector<T>& values)
{
    return static_cast<bool>(file.write(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T)));
}

template<class Read>
bool read(const std::filesystem::path& path, Read readPayload)
{
    if (path.empty()) return false;
    std::ifstream file(path, std::ios::binary);
    return file && readPayload(file) && file.peek() == std::char_traits<char>::eof() && !file.bad();
}

template<class Write>
void write(const std::filesystem::path& path, Write writePayload)
{
    if (path.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return;
    auto temporary = path;
    temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (file && writePayload(file)) {
        file.close();
        if (file && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return;
    } else {
        file.close();
    }
    std::filesystem::remove(temporary, error);
}

} // namespace renderCache
