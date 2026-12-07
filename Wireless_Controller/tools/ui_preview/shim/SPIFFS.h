// In-memory SPIFFS for the host UI preview (starts empty, so no custom car images are found).
#pragma once

#include <Arduino.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

class File
{
public:
    File() {}
    File(std::vector<uint8_t> *data, bool append) : data_(data), pos_(append ? data->size() : 0) {}
    explicit operator bool() const { return data_ != nullptr; }
    size_t size() const { return data_ ? data_->size() : 0; }
    size_t write(const uint8_t *b, size_t n)
    {
        if (!data_)
            return 0;
        data_->insert(data_->end(), b, b + n);
        return n;
    }
    size_t readBytes(char *b, size_t n)
    {
        if (!data_)
            return 0;
        size_t c = std::min(n, data_->size() - pos_);
        memcpy(b, data_->data() + pos_, c);
        pos_ += c;
        return c;
    }
    void close() { data_ = nullptr; }

private:
    std::vector<uint8_t> *data_ = nullptr;
    size_t pos_ = 0;
};

class HostFS
{
public:
    bool begin(bool = false) { return true; }
    bool exists(const char *p) { return files_.count(p) != 0; }
    bool remove(const char *p) { return files_.erase(p) != 0; }
    bool rename(const char *a, const char *b)
    {
        auto it = files_.find(a);
        if (it == files_.end())
            return false;
        files_[b] = it->second;
        files_.erase(it);
        return true;
    }
    File open(const char *p, const char *mode = "r", bool create = false)
    {
        bool write = mode[0] == 'w' || mode[0] == 'a';
        if (!write && !exists(p))
            return File();
        if (write && !create && !exists(p) && mode[0] == 'a')
            return File();
        std::vector<uint8_t> &d = files_[p];
        if (mode[0] == 'w')
            d.clear();
        return File(&d, mode[0] == 'a');
    }

private:
    std::map<std::string, std::vector<uint8_t>> files_;
};
extern HostFS SPIFFS;
