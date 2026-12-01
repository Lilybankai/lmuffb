#pragma once
// Minimal JSON for the Apex NDJSON protocol: no external libraries.
//  - JsonWriter builds one object per line, with proper string escaping. Input strings are taken
//    as UTF-8; bytes that aren't valid UTF-8 (e.g. a Windows-1252 car name) are read as Latin-1,
//    so the output is always valid UTF-8 JSON.
//  - ParseFlatObject reads one flat object: string / number / bool / null values only.
#include <map>
#include <string>
#include <vector>

std::string JsonEscape(const std::string& utf8);   // with the surrounding quotes
std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);

class JsonWriter {
public:
    JsonWriter() { s_.reserve(2048); }
    JsonWriter& Begin(const char* key = nullptr);     // {   (key = nullptr at top level / in arrays)
    JsonWriter& End();                                 // }
    JsonWriter& BeginArr(const char* key);             // [
    JsonWriter& EndArr();                              // ]
    JsonWriter& Str(const char* key, const std::string& utf8);
    JsonWriter& Str(const char* key, const std::wstring& w) { return Str(key, WideToUtf8(w)); }
    JsonWriter& Num(const char* key, double v);        // NaN / inf -> 0
    JsonWriter& Int(const char* key, long long v);
    JsonWriter& Bool(const char* key, bool v);
    const std::string& Text() const { return s_; }
private:
    void Sep(const char* key);
    std::string s_;
    std::vector<bool> first_;
};

struct JsonValue {
    enum Type { Null, Bool, Num, Str } type = Null;
    bool b = false;
    double n = 0;
    std::string s;   // UTF-8
};
using JsonObject = std::map<std::string, JsonValue>;

// false on anything that isn't exactly one flat JSON object (nested values, trailing junk, bad escapes...).
bool ParseFlatObject(const std::string& line, JsonObject& out);
