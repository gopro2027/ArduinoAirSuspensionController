// In-memory NVS for the host UI preview; the real preferencable.cpp runs on top of it.
#pragma once

#include <Arduino.h>

#include <map>
#include <string>

class Preferences
{
public:
    bool begin(const char *, bool = false) { return true; }
    void end() {}
    bool isKey(const char *k) { return u64_.count(k) || dbl_.count(k) || str_.count(k); }
    bool remove(const char *k)
    {
        u64_.erase(k);
        dbl_.erase(k);
        str_.erase(k);
        return true;
    }
    size_t putULong64(const char *k, uint64_t v) { u64_[k] = v; return 8; }
    uint64_t getULong64(const char *k, uint64_t def = 0) { auto it = u64_.find(k); return it == u64_.end() ? def : it->second; }
    size_t putDouble(const char *k, double v) { dbl_[k] = v; return 8; }
    double getDouble(const char *k, double def = 0) { auto it = dbl_.find(k); return it == dbl_.end() ? def : it->second; }
    size_t putString(const char *k, const String &v) { str_[k] = v.c_str(); return v.length(); }
    String getString(const char *k, const String &def = String()) { auto it = str_.find(k); return it == str_.end() ? def : String(it->second); }

private:
    std::map<std::string, uint64_t> u64_;
    std::map<std::string, double> dbl_;
    std::map<std::string, std::string> str_;
};
