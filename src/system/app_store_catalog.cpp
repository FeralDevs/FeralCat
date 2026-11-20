/**
 * @file  app_store_catalog.cpp
 * @brief See app_store_catalog.h. Small strict JSON reader for the catalog.
 */
#include "app_store_catalog.h"
#include <string.h>

/* ── Validators ─────────────────────────────────────────────────────────── */
bool as_valid_id(const char* id)
{
    size_t n = 0;
    for (; id[n]; ++n) {
        char c = id[n];
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok || n >= 31) return false;
    }
    return n > 0;
}

bool as_valid_path(const char* path)
{
    if (!path[0] || path[0] == '/') return false;
    const char* seg = path;
    for (const char* c = path;; ++c) {
        if (*c == '/' || *c == '\0') {
            size_t L = (size_t)(c - seg);
            if (L == 0) return false;                               /* "//" or trailing '/' */
            if (seg[0] == '.' && (L == 1 || (L == 2 && seg[1] == '.'))) return false;
            if (*c == '\0') return true;
            seg = c + 1;
            continue;
        }
        bool ok = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
                  (*c >= '0' && *c <= '9') || *c == '.' || *c == '_' || *c == '-';
        if (!ok) return false;
    }
}

bool as_parse_version(const char* s, uint32_t out[3])
{
    if (*s == 'v' || *s == 'V') ++s;
    for (int i = 0; i < 3; ++i) {
        if (*s < '0' || *s > '9') return false;
        uint32_t v = 0; int digits = 0;
        while (*s >= '0' && *s <= '9') {
            if (++digits > 9) return false;
            v = v * 10 + (uint32_t)(*s++ - '0');
        }
        out[i] = v;
        if (i < 2) { if (*s != '.') return false; ++s; }
    }
    return *s == '\0' || *s == '-' || *s == '+';
}

int as_version_cmp(const char* a, const char* b, bool* ok)
{
    uint32_t va[3], vb[3];
    *ok = as_parse_version(a, va) && as_parse_version(b, vb);
    if (!*ok) return 0;
    for (int i = 0; i < 3; ++i)
        if (va[i] != vb[i]) return va[i] < vb[i] ? -1 : 1;
    return 0;
}

/* ── JSON reader ────────────────────────────────────────────────────────── */
namespace {

const int MAX_DEPTH = 16;

struct Reader {
    const char* p;
    const char* end;
    int depth;

    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    bool eat(char c) { ws(); if (p < end && *p == c) { ++p; return true; } return false; }
    bool peek(char c) { ws(); return p < end && *p == c; }

    /* Decode a string into out[cap] (out may be null to skip). *trunc is set
     * when the value did not fit; out is then cut at a UTF-8 boundary. */
    bool str(char* out, size_t cap, bool* trunc)
    {
        size_t n = 0; bool cut = false;
        if (!eat('"')) return false;
        auto emit = [&](const char* b, size_t k) {
            if (!out || cut) return;
            if (n + k < cap) { memcpy(out + n, b, k); n += k; }
            else cut = true;
        };
        while (true) {
            if (p >= end) return false;
            unsigned char c = (unsigned char)*p++;
            if (c == '"') break;
            if (c < 0x20) return false;
            if (c != '\\') {
                /* Raw UTF-8 lead byte: emit the whole sequence at once so a
                 * truncated value never ends in half a character. */
                size_t k = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
                if (!k || (size_t)(end - p) < k - 1) return false;
                for (size_t i = 1; i < k; ++i)
                    if (((unsigned char)p[i - 1] & 0xC0) != 0x80) return false;
                emit(p - 1, k); p += k - 1;
                continue;
            }
            if (p >= end) return false;
            char e = *p++;
            uint32_t cp;
            switch (e) {
            case '"': case '\\': case '/': emit(&e, 1); continue;
            case 'b': case 'f': case 'n': case 'r': case 't': emit(" ", 1); continue;
            case 'u':
                if (!hex4(&cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    uint32_t lo;
                    if (end - p < 2 || p[0] != '\\' || p[1] != 'u') return false;
                    p += 2;
                    if (!hex4(&lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
                if (cp < 0x20) cp = ' ';
                {
                    char u[4]; size_t k;
                    if (cp < 0x80)         { u[0] = (char)cp; k = 1; }
                    else if (cp < 0x800)   { u[0] = (char)(0xC0 | cp >> 6);  u[1] = (char)(0x80 | (cp & 0x3F)); k = 2; }
                    else if (cp < 0x10000) { u[0] = (char)(0xE0 | cp >> 12); u[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                                             u[2] = (char)(0x80 | (cp & 0x3F)); k = 3; }
                    else                   { u[0] = (char)(0xF0 | cp >> 18); u[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
                                             u[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); u[3] = (char)(0x80 | (cp & 0x3F)); k = 4; }
                    emit(u, k);
                }
                continue;
            default: return false;
            }
        }
        if (out && cap) out[n] = '\0';
        if (trunc) *trunc = cut;
        return true;
    }

    bool hex4(uint32_t* v)
    {
        if (end - p < 4) return false;
        *v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = *p++; int d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return false;
            *v = *v << 4 | (uint32_t)d;
        }
        return true;
    }

    /* JSON number. *is_uint is true only for a non-negative integer that fits
     * in 32 bits (the only kind of number the catalog uses). */
    bool num(uint32_t* v, bool* is_uint)
    {
        ws();
        bool neg = false, frac = false, big = false; uint64_t acc = 0;
        if (p < end && *p == '-') { neg = true; ++p; }
        if (p >= end || *p < '0' || *p > '9') return false;
        while (p < end && *p >= '0' && *p <= '9') {
            acc = acc * 10 + (uint64_t)(*p++ - '0');
            if (acc > 0xFFFFFFFFull) { big = true; acc = 0xFFFFFFFFull; }
        }
        if (p < end && *p == '.') {
            frac = true; ++p;
            if (p >= end || *p < '0' || *p > '9') return false;
            while (p < end && *p >= '0' && *p <= '9') ++p;
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            frac = true; ++p;
            if (p < end && (*p == '+' || *p == '-')) ++p;
            if (p >= end || *p < '0' || *p > '9') return false;
            while (p < end && *p >= '0' && *p <= '9') ++p;
        }
        *is_uint = !neg && !frac && !big;
        *v = *is_uint ? (uint32_t)acc : 0;
        return true;
    }

    bool lit(const char* w)
    {
        size_t L = strlen(w);
        if ((size_t)(end - p) < L || memcmp(p, w, L)) return false;
        p += L; return true;
    }

    bool skip()
    {
        ws();
        if (p >= end) return false;
        if (*p == '"') return str(nullptr, 0, nullptr);
        if (*p == 't') return lit("true");
        if (*p == 'f') return lit("false");
        if (*p == 'n') return lit("null");
        if (*p == '{' || *p == '[') {
            char close = *p == '{' ? '}' : ']';
            bool obj = *p == '{';
            if (++depth > MAX_DEPTH) return false;
            ++p;
            if (eat(close)) { --depth; return true; }
            do {
                if (obj) { if (!str(nullptr, 0, nullptr) || !eat(':')) return false; }
                if (!skip()) return false;
            } while (eat(','));
            if (!eat(close)) return false;
            --depth; return true;
        }
        uint32_t v; bool u;
        return num(&v, &u);
    }
};

bool parse_sha256(const char* hex, uint8_t out[32])
{
    if (strlen(hex) != 64) return false;
    for (int i = 0; i < 64; ++i) {
        char c = hex[i]; int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        if (i & 1) out[i / 2] |= (uint8_t)d; else out[i / 2] = (uint8_t)(d << 4);
    }
    return true;
}

enum : uint32_t {
    F_ID = 1u << 0, F_NAME = 1u << 1, F_AUTHOR = 1u << 2, F_VERSION = 1u << 3,
    F_ICON = 1u << 4, F_MINFW = 1u << 5, F_SIZE = 1u << 6, F_SHA = 1u << 7,
    F_MSIZE = 1u << 8, F_MSHA = 1u << 9, F_ELF = 1u << 10, F_SIG = 1u << 11,
    F_MAN = 1u << 12, F_FILES = 1u << 13, F_DESC = 1u << 14,
};
const uint32_t F_REQUIRED = F_ID | F_NAME | F_VERSION | F_MINFW | F_SIZE | F_SHA |
                            F_MSIZE | F_MSHA | F_ELF | F_SIG | F_MAN;

/* Parse one app object. Returns false on a JSON syntax error (the whole
 * catalog is then malformed); *valid reports whether the entry is usable. */
bool parse_app(Reader& r, StoreApp& a, bool* valid)
{
    memset(&a, 0, sizeof(a));
    uint32_t seen = 0; bool ok = true;
    char hex[72];

    /* A string field. Exact fields must fit; display fields may be cut. */
    auto field = [&](uint32_t bit, char* out, size_t cap, bool exact) -> bool {
        if (seen & bit) ok = false;                          /* duplicate key */
        seen |= bit;
        if (!r.peek('"')) { ok = false; return r.skip(); }
        bool trunc = false;
        if (!r.str(out, cap, &trunc)) return false;
        if (trunc && exact) ok = false;
        return true;
    };
    auto uint_field = [&](uint32_t bit, uint32_t* out, uint32_t max) -> bool {
        if (seen & bit) ok = false;
        seen |= bit;
        if (r.peek('"') || r.peek('{') || r.peek('[')) { ok = false; return r.skip(); }
        if (r.peek('t') || r.peek('f') || r.peek('n')) { ok = false; return r.skip(); }
        bool is_uint;
        if (!r.num(out, &is_uint)) return false;
        if (!is_uint || *out == 0 || *out > max) ok = false;
        return true;
    };
    auto sha_field = [&](uint32_t bit, uint8_t out[32]) -> bool {
        if (!field(bit, hex, sizeof(hex), true)) return false;
        if (!parse_sha256(hex, out)) ok = false;
        return true;
    };

    if (!r.eat('{')) return false;
    if (++r.depth > MAX_DEPTH) return false;
    if (!r.eat('}')) {
        do {
            char key[24]; bool kt = false;
            if (!r.str(key, sizeof(key), &kt) || !r.eat(':')) return false;
            bool sx = true;
            if (kt)                                   sx = r.skip();
            else if (!strcmp(key, "id"))              sx = field(F_ID, a.id, sizeof(a.id), true);
            else if (!strcmp(key, "name"))            sx = field(F_NAME, a.name, sizeof(a.name), false);
            else if (!strcmp(key, "author"))          sx = field(F_AUTHOR, a.author, sizeof(a.author), false);
            else if (!strcmp(key, "version"))         sx = field(F_VERSION, a.version, sizeof(a.version), true);
            else if (!strcmp(key, "icon"))            sx = field(F_ICON, a.icon, sizeof(a.icon), false);
            else if (!strcmp(key, "description"))     sx = field(F_DESC, nullptr, 0, false);
            else if (!strcmp(key, "min_fw"))          sx = field(F_MINFW, a.min_fw, sizeof(a.min_fw), true);
            else if (!strcmp(key, "size"))            sx = uint_field(F_SIZE, &a.elf_size, AS_ELF_MAX_BYTES);
            else if (!strcmp(key, "manifest_size"))   sx = uint_field(F_MSIZE, &a.man_size, AS_MANIFEST_MAX_BYTES);
            else if (!strcmp(key, "sha256"))          sx = sha_field(F_SHA, a.elf_sha256);
            else if (!strcmp(key, "manifest_sha256")) sx = sha_field(F_MSHA, a.man_sha256);
            else if (!strcmp(key, "files")) {
                if (seen & F_FILES) ok = false;
                seen |= F_FILES;
                if (!r.peek('{')) { ok = false; sx = r.skip(); }
                else {
                    r.eat('{');
                    if (++r.depth > MAX_DEPTH) return false;
                    if (!r.eat('}')) {
                        do {
                            char fk[16]; bool ft = false;
                            if (!r.str(fk, sizeof(fk), &ft) || !r.eat(':')) return false;
                            bool fx;
                            if (ft)                           fx = r.skip();
                            else if (!strcmp(fk, "elf"))      fx = field(F_ELF, a.elf, sizeof(a.elf), true);
                            else if (!strcmp(fk, "sig"))      fx = field(F_SIG, a.sig, sizeof(a.sig), true);
                            else if (!strcmp(fk, "manifest")) fx = field(F_MAN, a.manifest, sizeof(a.manifest), true);
                            else                              fx = r.skip();
                            if (!fx) return false;
                        } while (r.eat(','));
                        if (!r.eat('}')) return false;
                    }
                    --r.depth;
                }
            }
            else sx = r.skip();
            if (!sx) return false;
        } while (r.eat(','));
        if (!r.eat('}')) return false;
    }
    --r.depth;

    uint32_t v[3];
    *valid = ok && (seen & F_REQUIRED) == F_REQUIRED &&
             as_valid_id(a.id) && a.name[0] &&
             as_parse_version(a.version, v) && as_parse_version(a.min_fw, v) &&
             as_valid_path(a.elf) && as_valid_path(a.sig) && as_valid_path(a.manifest);
    a.state = AS_NEW;
    return true;
}

} // namespace

AsCatalogError as_catalog_parse(const char* json, size_t len,
                                StoreApp* out, int max, int* count,
                                AsCatalogInfo* info)
{
    Reader r{json, json + len, 0};
    memset(info, 0, sizeof(*info));
    *count = 0;
    bool have_schema = false, have_seq = false, have_apps = false;
    uint32_t schema = 0, seq = 0; bool schema_uint = false, seq_uint = false;

    if (!r.eat('{')) return AS_CAT_MALFORMED;
    r.depth = 1;
    if (!r.eat('}')) {
        do {
            char key[16]; bool kt = false;
            if (!r.str(key, sizeof(key), &kt) || !r.eat(':')) return AS_CAT_MALFORMED;
            if (!kt && !strcmp(key, "schema")) {
                if (have_schema) return AS_CAT_MALFORMED;
                have_schema = true;
                if (!r.peek('-') && !(r.p < r.end && *r.p >= '0' && *r.p <= '9')) {
                    if (!r.skip()) return AS_CAT_MALFORMED;
                } else if (!r.num(&schema, &schema_uint)) return AS_CAT_MALFORMED;
            } else if (!kt && !strcmp(key, "seq")) {
                if (have_seq) return AS_CAT_MALFORMED;
                have_seq = true;
                if (!r.peek('-') && !(r.p < r.end && *r.p >= '0' && *r.p <= '9')) {
                    if (!r.skip()) return AS_CAT_MALFORMED;
                } else if (!r.num(&seq, &seq_uint)) return AS_CAT_MALFORMED;
            } else if (!kt && !strcmp(key, "apps")) {
                if (have_apps || !r.eat('[')) return AS_CAT_MALFORMED;
                have_apps = true;
                ++r.depth;
                if (!r.eat(']')) {
                    do {
                        StoreApp a; bool valid = false;
                        if (!r.peek('{') || !parse_app(r, a, &valid)) { *count = 0; return AS_CAT_MALFORMED; }
                        ++info->entries;
                        for (int i = 0; valid && i < *count; ++i)
                            if (!strcmp(out[i].id, a.id)) valid = false;   /* duplicate id */
                        if (!valid)              ++info->invalid;
                        else if (*count < max)   out[(*count)++] = a;
                        else                     ++info->overflow;
                    } while (r.eat(','));
                    if (!r.eat(']')) { *count = 0; return AS_CAT_MALFORMED; }
                }
                --r.depth;
            } else if (!r.skip()) return AS_CAT_MALFORMED;
        } while (r.eat(','));
        if (!r.eat('}')) { *count = 0; return AS_CAT_MALFORMED; }
    }
    r.ws();
    if (r.p != r.end || !have_apps) { *count = 0; return AS_CAT_MALFORMED; }
    if (!have_schema || !schema_uint || schema != AS_CATALOG_SCHEMA) { *count = 0; return AS_CAT_SCHEMA; }
    if (!have_seq || !seq_uint || seq == 0) { *count = 0; return AS_CAT_NO_SEQ; }
    info->seq = seq;
    return AS_CAT_OK;
}
