// Machine snapshots: one visitor per device writes or reads its state in a fixed order.
// The same function serves both directions (and a CHECK pass that only reads, to validate a
// snapshot before anything in the machine is changed).
#pragma once
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <type_traits>
#include <vector>

struct StateIO {
    enum Mode { SAVE, LOAD, CHECK } mode;
    std::vector<uint8_t> *out = nullptr;
    const uint8_t *in = nullptr;
    size_t size = 0, pos = 0;
    bool ok = true;

    static StateIO saver(std::vector<uint8_t> &dst) { StateIO s{ SAVE }; s.out = &dst; return s; }
    static StateIO loader(const std::vector<uint8_t> &src, bool check_only) {
        StateIO s{ check_only ? CHECK : LOAD }; s.in = src.data(); s.size = src.size(); return s;
    }
    bool saving() const { return mode == SAVE; }
    bool storing() const { return mode == LOAD; }   // values are written into the machine

    void raw(void *p, size_t n) {
        if (mode == SAVE) { const uint8_t *b = (const uint8_t *)p; out->insert(out->end(), b, b + n); return; }
        if (!ok || pos + n > size) { ok = false; return; }
        if (mode == LOAD) memcpy(p, in + pos, n);
        pos += n;
    }
    // read in the CHECK pass too (headers that decide whether the rest can be read)
    void keep_bytes(void *p, size_t n) {
        if (mode == SAVE) { raw(p, n); return; }
        if (!ok || pos + n > size) { ok = false; return; }
        memcpy(p, in + pos, n); pos += n;
    }
    template <class T> void keep(T &v) { static_assert(std::is_trivially_copyable<T>::value, "plain value"); keep_bytes(&v, sizeof v); }
    template <class T> void pod(T &v) {
        static_assert(std::is_trivially_copyable<T>::value, "pod() needs a plain value");
        if (mode == CHECK) { T tmp{}; raw(&tmp, sizeof tmp); return; }
        raw(&v, sizeof v);
    }
    // a length written before the data; refused when larger than `limit` elements
    uint64_t length(uint64_t n, uint64_t limit) {
        keep(n);
        if (n > limit) ok = false;
        return ok ? n : 0;
    }
    template <class T> void vec(std::vector<T> &v, uint64_t limit = 64u << 20) {
        static_assert(std::is_trivially_copyable<T>::value, "vec() needs plain values");
        const uint64_t n = length(v.size(), limit);
        if (!ok) return;
        if (mode == LOAD) v.resize((size_t)n);
        if (mode == CHECK) { if (pos + n * sizeof(T) > size) ok = false; else pos += (size_t)(n * sizeof(T)); return; }
        if (n) raw(v.data(), (size_t)(n * sizeof(T)));
    }
    template <class T> void deq(std::deque<T> &d, uint64_t limit = 1u << 20) {
        static_assert(std::is_trivially_copyable<T>::value, "deq() needs plain values");
        const uint64_t n = length(d.size(), limit);
        if (!ok) return;
        if (mode == SAVE) { for (auto &x : d) { T t = x; raw(&t, sizeof t); } return; }
        std::deque<T> tmp;
        for (uint64_t i = 0; i < n && ok; i++) { T t{}; raw(&t, sizeof t); tmp.push_back(t); }
        if (mode == LOAD && ok) d.swap(tmp);
    }
    void str(std::string &s) {
        const uint64_t n = length(s.size(), 1u << 16);
        if (!ok) return;
        if (mode == SAVE) { raw(&s[0], (size_t)n); return; }
        std::string t((size_t)n, '\0');
        if (n) raw(&t[0], (size_t)n);
        if (mode == LOAD && ok) s.swap(t);
    }
};

// A simple byte-run packer for snapshots (sound memory is mostly empty until it is filled):
// a control byte c < 128 = c + 1 literal bytes follow; c >= 128 = the next byte repeated c - 125 times.
inline std::vector<uint8_t> state_pack(const std::vector<uint8_t> &src) {
    std::vector<uint8_t> out;
    out.reserve(src.size() / 2 + 16);
    size_t i = 0, n = src.size();
    while (i < n) {
        size_t r = 1;
        while (i + r < n && src[i + r] == src[i] && r < 130) r++;
        if (r >= 3) { out.push_back((uint8_t)(r + 125)); out.push_back(src[i]); i += r; continue; }
        size_t start = i, len = 0;
        while (i < n && len < 128) {
            size_t rr = 1;
            while (i + rr < n && src[i + rr] == src[i] && rr < 3) rr++;
            if (rr >= 3) break;
            i++; len++;
        }
        out.push_back((uint8_t)(len - 1));
        out.insert(out.end(), src.begin() + (long)start, src.begin() + (long)(start + len));
    }
    return out;
}

inline bool state_unpack(const uint8_t *p, size_t n, std::vector<uint8_t> &out, size_t limit = 64u << 20) {
    out.clear();
    size_t i = 0;
    while (i < n) {
        const uint8_t c = p[i++];
        if (c < 128) {
            const size_t len = (size_t)c + 1;
            if (i + len > n || out.size() + len > limit) return false;
            out.insert(out.end(), p + i, p + i + len); i += len;
        } else {
            if (i >= n) return false;
            const size_t len = (size_t)c - 125;
            if (out.size() + len > limit) return false;
            out.insert(out.end(), len, p[i++]);
        }
    }
    return true;
}
