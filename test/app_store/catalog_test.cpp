#include "app_store_catalog.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
unsigned checks = 0;
void require(bool condition, const char* message)
{
    ++checks;
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}

const char* SHA = "20765f7e78adb267773c950a91ac49d1987bd38dd7d162fefd2ed68629466113";

std::string app(const std::string& id, const std::string& extra = "", const std::string& drop = "")
{
    std::string fields[][2] = {
        {"id", "\"" + id + "\""}, {"name", "\"App " + id + "\""}, {"author", "\"FeralDevs\""},
        {"version", "\"1.0.0\""}, {"icon", "\"x\""}, {"description", "\"d \\u2014 e\""},
        {"min_fw", "\"0.11.2\""}, {"size", "4780"}, {"sha256", std::string("\"") + SHA + "\""},
        {"manifest_size", "99"}, {"manifest_sha256", std::string("\"") + SHA + "\""},
        {"files", "{\"elf\": \"apps/" + id + "/app.elf\", \"sig\": \"apps/" + id +
                  "/app.elf.sig\", \"manifest\": \"apps/" + id + "/manifest.ini\"}"},
    };
    std::string s = "{";
    bool first = true;
    for (auto& f : fields) {
        if (f[0] == drop) continue;
        if (!first) s += ", ";
        s += "\"" + f[0] + "\": " + f[1];
        first = false;
    }
    if (!extra.empty()) s += ", " + extra;
    return s + "}";
}

std::string catalog(const std::string& apps, const std::string& head = "\"schema\": 2, \"seq\": 7")
{
    return "{" + head + ", \"apps\": [" + apps + "]}";
}

StoreApp out[AS_MAX_APPS];
int count;
AsCatalogInfo info;

AsCatalogError parse(const std::string& s)
{
    /* Copy to an exact-size heap buffer so a read past the end is caught by
     * ASan/valgrind, and the parser never relies on a terminating NUL. */
    char* buf = (char*)std::malloc(s.size() ? s.size() : 1);
    std::memcpy(buf, s.data(), s.size());
    AsCatalogError e = as_catalog_parse(buf, s.size(), out, AS_MAX_APPS, &count, &info);
    std::free(buf);
    return e;
}

void test_validators()
{
    require(as_valid_id("wifianalyzer"), "plain id is valid");
    require(as_valid_id("a_b-9"), "id allows _ - digits");
    require(!as_valid_id(""), "empty id rejected");
    require(!as_valid_id("../x"), "traversal id rejected");
    require(!as_valid_id(".."), "dotdot id rejected");
    require(!as_valid_id("a/b"), "slash id rejected");
    require(!as_valid_id("App"), "uppercase id rejected");
    require(!as_valid_id("a.b"), "dot in id rejected");
    require(as_valid_id("abcdefghijabcdefghijabcdefghija"), "31-char id fits");
    require(!as_valid_id("abcdefghijabcdefghijabcdefghijab"), "32-char id rejected");

    require(as_valid_path("apps/x/app.elf"), "normal path valid");
    require(!as_valid_path("/apps/x"), "absolute path rejected");
    require(!as_valid_path("apps/../x"), "dotdot segment rejected");
    require(!as_valid_path("apps/./x"), "dot segment rejected");
    require(!as_valid_path("apps//x"), "empty segment rejected");
    require(!as_valid_path("apps/x/"), "trailing slash rejected");
    require(!as_valid_path("https://evil/x"), "url rejected");
    require(!as_valid_path("a?b"), "query rejected");
    require(as_valid_path("apps/..x/y"), "dots inside a name are fine");

    bool ok;
    require(as_version_cmp("v0.11.2", "0.11.2", &ok) == 0 && ok, "v prefix ignored");
    require(as_version_cmp("0.11.2", "0.12.0", &ok) < 0 && ok, "minor compare");
    require(as_version_cmp("1.0.10", "1.0.9", &ok) > 0 && ok, "numeric, not lexical");
    require(as_version_cmp("v0.12.0-rc1", "0.12.0", &ok) == 0 && ok, "suffix ignored");
    as_version_cmp("0.11", "0.11.2", &ok);
    require(!ok, "two-part version rejected");
    as_version_cmp("x", "0.11.2", &ok);
    require(!ok, "garbage version rejected");
    uint32_t v[3];
    require(!as_parse_version("1.2.3x", v), "trailing junk rejected");
    require(!as_parse_version("1.2.9999999999", v), "overlong component rejected");
}

void test_good_catalog()
{
    require(parse(catalog(app("aa") + "," + app("bb"))) == AS_CAT_OK, "good catalog parses");
    require(count == 2 && info.entries == 2 && info.invalid == 0 && info.overflow == 0, "two apps");
    require(info.seq == 7, "seq read");
    require(!std::strcmp(out[0].id, "aa") && !std::strcmp(out[1].id, "bb"), "ids kept in order");
    require(out[0].elf_size == 4780 && out[0].man_size == 99, "sizes read");
    require(out[0].elf_sha256[0] == 0x20 && out[0].elf_sha256[31] == 0x13, "sha256 decoded");
    require(!std::strcmp(out[0].elf, "apps/aa/app.elf"), "elf path");
    require(!std::strcmp(out[0].min_fw, "0.11.2"), "min_fw read");
    require(!std::strcmp(out[0].name, "App aa"), "name read");

    /* Keys in any order, unknown keys and nested values skipped. */
    std::string reordered = "{\"apps\": [" + app("cc", "\"future\": {\"a\": [1, 2.5e3, true, null]}") +
                            "], \"extra\": \"x\", \"seq\": 1, \"schema\": 2}";
    require(parse(reordered) == AS_CAT_OK && count == 1, "key order free, unknown keys skipped");
}

void test_top_level_errors()
{
    require(parse("") == AS_CAT_MALFORMED, "empty");
    require(parse("[]") == AS_CAT_MALFORMED, "array top level");
    require(parse(catalog(app("aa")) + "x") == AS_CAT_MALFORMED, "trailing garbage");
    std::string c = catalog(app("aa"));
    require(parse(c.substr(0, c.size() - 5)) == AS_CAT_MALFORMED, "truncated catalog");
    require(parse(catalog(app("aa"), "\"schema\": 1, \"seq\": 7")) == AS_CAT_SCHEMA, "old schema rejected");
    require(parse(catalog(app("aa"), "\"seq\": 7")) == AS_CAT_SCHEMA, "missing schema rejected");
    require(parse(catalog(app("aa"), "\"schema\": \"2\", \"seq\": 7")) == AS_CAT_SCHEMA, "string schema rejected");
    require(parse(catalog(app("aa"), "\"schema\": 2")) == AS_CAT_NO_SEQ, "missing seq rejected");
    require(parse(catalog(app("aa"), "\"schema\": 2, \"seq\": 0")) == AS_CAT_NO_SEQ, "zero seq rejected");
    require(parse(catalog(app("aa"), "\"schema\": 2, \"seq\": -1")) == AS_CAT_NO_SEQ, "negative seq rejected");
    require(parse(catalog(app("aa"), "\"schema\": 2, \"seq\": 1.5")) == AS_CAT_NO_SEQ, "fraction seq rejected");
    require(parse(catalog(app("aa"), "\"schema\": 2, \"seq\": 99999999999")) == AS_CAT_NO_SEQ, "huge seq rejected");
    require(parse(catalog(app("aa"), "\"schema\": 2, \"seq\": 1, \"seq\": 9")) == AS_CAT_MALFORMED, "duplicate seq");
    require(parse("{\"schema\": 2, \"seq\": 1}") == AS_CAT_MALFORMED, "missing apps");
    require(parse("{\"schema\": 2, \"seq\": 1, \"apps\": [1]}") == AS_CAT_MALFORMED, "non-object app");
    require(parse("{\"schema\": 2, \"seq\": 1, \"apps\": [], \"apps\": []}") == AS_CAT_MALFORMED, "duplicate apps");
    require(parse("{\"schema\": 2, \"seq\": 1, \"apps\": []}") == AS_CAT_OK && count == 0, "empty apps ok");
    require(parse(catalog(app("aa", "\"x\": \"a\nb\""))) == AS_CAT_MALFORMED, "raw control char in string");
    require(parse(catalog(app("aa", "\"x\": \"\\ud800\""))) == AS_CAT_MALFORMED, "lone surrogate");
    require(parse(catalog(app("aa", "\"x\": \"\\q\""))) == AS_CAT_MALFORMED, "bad escape");
    require(parse(catalog(app("aa", "\"x\": \"\xff\""))) == AS_CAT_MALFORMED, "invalid UTF-8 lead");

    std::string deep;
    for (int i = 0; i < 40; ++i) deep += "[";
    for (int i = 0; i < 40; ++i) deep += "]";
    require(parse(catalog(app("aa", "\"deep\": " + deep))) == AS_CAT_MALFORMED, "nesting limit");
}

void test_invalid_apps_skipped()
{
    const char* bad_ids[] = {"../evil", "..", "a/b", "UP", "", "a.b", "abcdefghijabcdefghijabcdefghijabc"};
    for (const char* id : bad_ids) {
        require(parse(catalog(app(id) + "," + app("ok"))) == AS_CAT_OK, "bad id does not break catalog");
        require(count == 1 && info.invalid == 1 && !std::strcmp(out[0].id, "ok"), "bad id skipped");
    }
    /* Escaped traversal must not sneak past the id check after decoding. */
    require(parse(catalog(app("\\u002e\\u002e\\/x"))) == AS_CAT_OK && count == 0, "escaped traversal id");

    const char* required[] = {"id", "name", "version", "min_fw", "size", "sha256",
                              "manifest_size", "manifest_sha256", "files"};
    for (const char* f : required) {
        require(parse(catalog(app("aa", "", f))) == AS_CAT_OK, "missing field parses");
        require(count == 0 && info.invalid == 1, "missing required field skips app");
    }
    require(parse(catalog(app("aa", "", "author"))) == AS_CAT_OK && count == 1, "author optional");
    require(parse(catalog(app("aa", "", "icon"))) == AS_CAT_OK && count == 1, "icon optional");

    struct { const char* extra; const char* why; } bad[] = {
        {"\"id\": \"bb\"",                      "duplicate key"},
        {"\"size\": 0",                         "zero size"},
        {"\"size\": 600000",                    "elf too large"},
        {"\"manifest_size\": 5000",             "manifest too large"},
        {"\"size\": \"4780\"",                  "string size"},
        {"\"size\": 1.5",                       "fraction size"},
        {"\"size\": -3",                        "negative size"},
        {"\"sha256\": \"abc\"",                 "short sha"},
        {"\"sha256\": 5",                       "numeric sha"},
        {"\"min_fw\": \"latest\"",              "bad min_fw"},
        {"\"version\": \"1.0\"",                "bad version"},
        {"\"version\": \"1.0.0-a-very-long-suffix\"", "version too long"},
    };
    for (auto& b : bad) {
        /* app() puts its own value first; the extra one becomes a duplicate
         * or overrides — either way the entry must be rejected. */
        require(parse(catalog(app("aa", b.extra))) == AS_CAT_OK, b.why);
        require(count == 0 && info.invalid == 1, b.why);
    }
    std::string badfiles[] = {
        "{\"elf\": \"/abs\", \"sig\": \"a\", \"manifest\": \"b\"}",
        "{\"elf\": \"apps/../../x\", \"sig\": \"a\", \"manifest\": \"b\"}",
        "{\"elf\": \"a\", \"sig\": \"a\"}",
        "\"apps/aa\"",
    };
    for (auto& f : badfiles) {
        std::string a = app("aa", "", "files");
        a.insert(a.size() - 1, ", \"files\": " + f);
        require(parse(catalog(a)) == AS_CAT_OK && count == 0 && info.invalid == 1, "bad files object");
    }

    require(parse(catalog(app("aa") + "," + app("aa"))) == AS_CAT_OK, "duplicate id parses");
    require(count == 1 && info.invalid == 1, "duplicate id skipped");
}

void test_limits_and_strings()
{
    std::string many;
    for (int i = 0; i < AS_MAX_APPS + 3; ++i) {
        if (i) many += ",";
        many += app("app" + std::to_string(i));
    }
    require(parse(catalog(many)) == AS_CAT_OK, "oversized catalog parses");
    require(count == AS_MAX_APPS && info.overflow == 3 && info.entries == AS_MAX_APPS + 3, "overflow counted");

    std::string longname = std::string(60, 'N');
    std::string a = app("aa", "", "name");
    a.insert(a.size() - 1, ", \"name\": \"" + longname + "\"");
    require(parse(catalog(a)) == AS_CAT_OK && count == 1, "long display name is truncated, not rejected");
    require(std::strlen(out[0].name) == sizeof(out[0].name) - 1, "name truncated to field");

    /* 47 bytes of ASCII then a 3-byte char: must not leave half a character. */
    a = app("aa", "", "name");
    a.insert(a.size() - 1, ", \"name\": \"" + std::string(46, 'x') + "\xe2\x80\x94\"");
    require(parse(catalog(a)) == AS_CAT_OK && count == 1, "utf8 name parses");
    require(std::strlen(out[0].name) == 46, "partial UTF-8 sequence dropped on truncation");

    a = app("aa", "", "name");
    a.insert(a.size() - 1, ", \"name\": \"A\\u00e9\\nB \\ud83d\\ude00\"");
    require(parse(catalog(a)) == AS_CAT_OK && count == 1, "escapes parse");
    require(!std::strcmp(out[0].name, "A\xc3\xa9 B \xf0\x9f\x98\x80"), "escapes decoded, newline flattened");
}
}

int main()
{
    test_validators();
    test_good_catalog();
    test_top_level_errors();
    test_invalid_apps_skipped();
    test_limits_and_strings();
    std::printf("app_store_catalog: %u checks passed\n", checks);
    return 0;
}
