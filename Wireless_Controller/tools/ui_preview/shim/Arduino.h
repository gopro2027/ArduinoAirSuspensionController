// Minimal Arduino API so the controller UI compiles on the host (UI preview only).
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef __cplusplus
#include <algorithm>
#include <functional>
#include <string>
#include <vector>
#endif

#include "freertos/FreeRTOS.h"

#define LOW 0
#define HIGH 1
#define INPUT 0
#define OUTPUT 1
#define DEC 10
#define HEX 16

typedef uint8_t byte;
typedef bool boolean;

#define F(s) (s)

uint32_t millis();
void delay(uint32_t ms);
void pinMode(int pin, int mode);
int digitalRead(int pin);

#define log_v(fmt, ...) ((void)0)
#define log_d(fmt, ...) ((void)0)
#define log_i(fmt, ...) printf("[I] " fmt "\n", ##__VA_ARGS__)
#define log_w(fmt, ...) printf("[W] " fmt "\n", ##__VA_ARGS__)
#define log_e(fmt, ...) printf("[E] " fmt "\n", ##__VA_ARGS__)

#ifdef __cplusplus
extern "C" {
#endif

// emscripten's musl already declares strlcpy, and not as static, so defining it again is a hard
// error there. MSYS2/UCRT doesn't ship it, which is why the fallback exists at all.
#ifndef __EMSCRIPTEN__
static inline size_t strlcpy(char *dst, const char *src, size_t size)
{
    size_t n = strlen(src);
    if (size)
    {
        size_t c = n < size - 1 ? n : size - 1;
        memcpy(dst, src, c);
        dst[c] = 0;
    }
    return n;
}
#endif

// The mirror image: itoa() is an Arduino/avr-libc extension, which mingw happens to ship and musl
// does not, so the wasm build has to supply it. It is not standard C -- there is no portable
// function to fall back on, and the alternative is editing seventeen firmware call sites, which
// is a worse trade than one host-only definition.
//
// Base 10 is the only base this UI asks for, and printf already renders it correctly, INT_MIN
// included. Hand-rolling that case is how the previous version of this shim got it wrong: it
// negated through long, which is 32 bits under wasm32, so -(long)INT_MIN overflowed. Other bases
// read the value as unsigned, as avr-libc does.
#ifdef __EMSCRIPTEN__
static inline char *itoa(int value, char *str, int base)
{
    if (base == 10)
    {
        sprintf(str, "%d", value);
        return str;
    }

    unsigned int mag = (unsigned int)value;
    char *p = str;
    do
    {
        const unsigned int d = mag % (unsigned int)base;
        *p++ = (char)(d < 10 ? '0' + d : 'a' + (d - 10));
        mag /= (unsigned int)base;
    } while (mag);
    *p = 0;
    for (char *a = str, *b = p - 1; a < b; a++, b--)
    {
        const char t = *a;
        *a = *b;
        *b = t;
    }
    return str;
}
#endif

#ifdef __cplusplus
}

/** Arduino String backed by std::string; only what this code base uses. */
class String
{
public:
    String() {}
    String(const char *s) : s_(s ? s : "") {}
    String(const char *s, size_t n) : s_(s ? std::string(s, n) : std::string()) {}
    String(const std::string &s) : s_(s) {}
    String(char c) : s_(1, c) {}
    String(int v) : s_(std::to_string(v)) {}
    String(unsigned int v) : s_(std::to_string(v)) {}
    String(long v) : s_(std::to_string(v)) {}
    String(unsigned long v) : s_(std::to_string(v)) {}

    const char *c_str() const { return s_.c_str(); }
    unsigned int length() const { return (unsigned int)s_.size(); }
    bool isEmpty() const { return s_.empty(); }
    bool equals(const String &o) const { return s_ == o.s_; }
    char operator[](unsigned int i) const { return i < s_.size() ? s_[i] : 0; }
    char charAt(unsigned int i) const { return (*this)[i]; }
    long toInt() const { return strtol(s_.c_str(), nullptr, 10); }
    float toFloat() const { return strtof(s_.c_str(), nullptr); }
    int indexOf(char c, unsigned int from = 0) const { size_t p = s_.find(c, from); return p == std::string::npos ? -1 : (int)p; }
    int indexOf(const String &t, unsigned int from = 0) const { size_t p = s_.find(t.s_, from); return p == std::string::npos ? -1 : (int)p; }
    String substring(unsigned int from) const { return from < s_.size() ? String(s_.substr(from)) : String(); }
    String substring(unsigned int from, unsigned int to) const { return from < s_.size() && to > from ? String(s_.substr(from, to - from)) : String(); }
    bool startsWith(const String &p) const { return s_.rfind(p.s_, 0) == 0; }
    void trim()
    {
        size_t a = s_.find_first_not_of(" \t\r\n");
        size_t b = s_.find_last_not_of(" \t\r\n");
        s_ = a == std::string::npos ? std::string() : s_.substr(a, b - a + 1);
    }

    String &operator+=(const String &o) { s_ += o.s_; return *this; }
    String &operator+=(const char *o) { s_ += o ? o : ""; return *this; }
    String &operator+=(char c) { s_ += c; return *this; }
    friend String operator+(const String &a, const String &b) { return String(a.s_ + b.s_); }
    friend String operator+(const String &a, const char *b) { return String(a.s_ + (b ? b : "")); }
    friend String operator+(const char *a, const String &b) { return String((a ? a : "") + b.s_); }
    bool operator==(const String &o) const { return s_ == o.s_; }
    bool operator==(const char *o) const { return s_ == (o ? o : ""); }
    bool operator!=(const String &o) const { return s_ != o.s_; }
    bool operator!=(const char *o) const { return !(*this == o); }

private:
    std::string s_;
};

/** Serial -> stdout. */
class HostSerial
{
public:
    void begin(unsigned long) {}
    void print(const char *s) { fputs(s, stdout); }
    void print(const String &s) { print(s.c_str()); }
    void print(char c) { putchar(c); }
    void print(long v, int base = DEC) { printf(base == HEX ? "%lX" : "%ld", v); }
    void print(int v, int base = DEC) { print((long)v, base); }
    void print(unsigned int v, int base = DEC) { print((long)v, base); }
    void print(unsigned char v, int base = DEC) { print((long)v, base); }
    void print(unsigned long v, int base = DEC) { print((long)v, base); }
    void print(double v) { printf("%.2f", v); }
    template <typename T> void println(T v) { print(v); putchar('\n'); }
    template <typename T> void println(T v, int base) { print(v, base); putchar('\n'); }
    void println() { putchar('\n'); }
    template <typename... A> void printf(const char *fmt, A... a) { ::printf(fmt, a...); }
};
extern HostSerial Serial;

/** ESP -> constants; restart() just logs. */
class HostESP
{
public:
    void restart() { ::printf("[ESP] restart() requested (ignored)\n"); }
    uint32_t getFreeHeap() { return 200000; }
    uint32_t getMinFreeHeap() { return 150000; }
    uint32_t getMaxAllocHeap() { return 100000; }
    uint32_t getPsramSize() { return 8 * 1024 * 1024; }
    const char *getSdkVersion() { return "host"; }
};
extern HostESP ESP;
#endif
