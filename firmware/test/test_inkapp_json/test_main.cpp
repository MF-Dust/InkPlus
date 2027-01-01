#include <unity.h>
#include <cstring>
#include <initializer_list>
#include <string_view>
#include "inkapp_json.h"

using namespace runtime::inkapp;
using core::ErrorCode;
using services::JsonKind;
using std::string_view;

namespace {

void check(string_view json, std::initializer_list<string_view> path, ErrorCode code,
           const char* text = "", JsonKind kind = JsonKind::kString) {
    char out[32] = "stale";
    const auto result = extractJsonField(json, path.begin(), path.size(), out, sizeof(out));
    TEST_ASSERT_EQUAL_INT(int(code), int(result.error()));
    TEST_ASSERT_EQUAL_STRING(text, out);
    if (result) TEST_ASSERT_EQUAL_INT(int(kind), int(result.value()));
}

void test_path_is_local_and_skips_unrelated_values() {
    const auto json = R"({"x":0,"rows":[{"x":1},{"xx":2,"x":-0.125E+03}],"tail":[{},[]]})";
    check(json, {"rows", "1", "x"}, ErrorCode::kOk, "-0.125E+03", JsonKind::kNumber);
    check(json, {"rows", "01", "x"}, ErrorCode::kNotFound);
    check(json, {"rows", "9999999999999999999"}, ErrorCode::kNotFound);
    check(json, {"rows", "0"}, ErrorCode::kUnsupported);
    check(json, {"x", "child"}, ErrorCode::kNotFound);
    check(R"([true])", {"0"}, ErrorCode::kOk, "true", JsonKind::kBool);
    check(R"({"0":2,"00":3})", {"00"}, ErrorCode::kOk, "3", JsonKind::kNumber);
    check(R"({"x":false})", {"x"}, ErrorCode::kOk, "false", JsonKind::kBool);
    check(R"([null])", {"0"}, ErrorCode::kOk, "null", JsonKind::kNull);
    check(R"(["null"])", {"0"}, ErrorCode::kOk, "null");
    check(R"({"a.b":{"":""}})", {"a.b", ""}, ErrorCode::kOk);
    check(R"({"skip":{"x":0},"x":[1,2]})", {"x", "2"}, ErrorCode::kNotFound);
    check(" \t{ \"x\" : -0 }\r\n", {"x"}, ErrorCode::kOk, "-0", JsonKind::kNumber);
}

void test_array_index_cannot_wrap_or_match_another_branch() {
    // The largest array in 512 bytes has 255 elements, indices 0 through 254.
    static char json[512];
    size_t n = 0;
    json[n++] = '[';
    for (unsigned i = 0; i < 254; ++i) {
        json[n++] = '0';
        json[n++] = ',';
    }
    json[n++] = '7';
    json[n++] = ']';
    json[n++] = ' ';
    const string_view full(json, n);
    check(full, {"254"}, ErrorCode::kOk, "7", JsonKind::kNumber);
    for (const char* index : {"255", "256", "510", "-1", "+1", "", "1a"}) {
        check(full, {index}, ErrorCode::kNotFound);
    }
    const auto rows = R"([{"x":{"y":[1]}},{"x":{"y":[2]}},{"x":{"y":[3]}}])";
    check(rows, {"1", "x", "y", "0"}, ErrorCode::kOk, "2", JsonKind::kNumber);
    check(rows, {"1", "x", "y", "1"}, ErrorCode::kNotFound);
}

void test_decoded_keys_and_utf8() {
    check(R"({"\u4e2d\"":"中\u6587\uD83D\ude00\/\\\"\b\f\n\r\t"})", {"中\""},
          ErrorCode::kOk, "中文😀/\\\"\b\f\n\r\t");
    check(R"({"x":1,"\u0078":2})", {"x"}, ErrorCode::kCorrupted);
    check(R"({"a":{},"a":{"x":2}})", {"a", "x"}, ErrorCode::kCorrupted);
    check(R"({"a":{"x":1},"b":{"x":2,"x":3}})", {"a", "x"}, ErrorCode::kOk, "1", JsonKind::kNumber);
    check(R"({"a":{"x":1},"b":{"x":2,"x":3}})", {"b", "x"}, ErrorCode::kCorrupted);
    check(R"({"\uD83D\uDE00":"\udbff\udfff"})", {"😀"}, ErrorCode::kOk, "\xf4\x8f\xbf\xbf");
    check("{\"x\":1,\"\xed\xa0\x80\":0}", {"x"}, ErrorCode::kCorrupted);
    check("{\"x\":1,\"skip\":\"\xf4\x90\x80\x80\"}", {"x"}, ErrorCode::kCorrupted);
    check(R"({"text":"long ignored string larger than the output buffer","x":"ok"})", {"x"}, ErrorCode::kOk, "ok");
}

void test_invalid_input_never_releases_a_partial_match() {
    for (const char* bad : {"", "{", "{\"x\" 1}", R"({"x":1,})", R"({"x":1}[])", R"({"x":1,"y":[0,]})",
                            R"({"x":1,"y":[})", R"({"x":1,"y":tru})", R"({"x":1,"y":"\u12"})",
                            R"({"x":01})", R"({"x":-.1})", R"({"x":1.})", R"({"x":1e+})", R"({"x":NaN})",
                            R"({"x":"\q"})", R"({"x":"\u0000"})", R"({"x":"\uD800"})", R"({"x":"\uDC00"})",
                            R"({"x":"\ud800\u1234"})", "{\"x\":\"\n\"}", "{\"x\":1,\"y\":\"\xc0\x80\"}"}) {
        check(bad, {"x"}, ErrorCode::kCorrupted);
    }
    constexpr char doc[] = R"({"x":"\uD83D\uDE00","other":[true,false]})";
    for (size_t n = 0; n < sizeof(doc) - 1; ++n) check({doc, n}, {"x"}, ErrorCode::kCorrupted);
    check({doc, sizeof(doc)}, {"x"}, ErrorCode::kCorrupted);  // NUL is inside the input span.
}

void test_explicit_lengths_and_output_capacity() {
    const string_view key = "x";
    const char data[] = {'{','"','x','"',':','"','a','"','}'};
    char out[6]{};
    TEST_ASSERT_TRUE(extractJsonField({data, sizeof(data)}, &key, 1, out, 2).ok());
    TEST_ASSERT_EQUAL_STRING("a", out);
    const auto json = R"({"x":"\ud83d\ude00"})";
    TEST_ASSERT_TRUE(extractJsonField(json, &key, 1, out, 5).ok());
    TEST_ASSERT_EQUAL_STRING("😀", out);
    out[4] = '!';
    TEST_ASSERT_TRUE(extractJsonField(json, &key, 1, out, 4).error() == ErrorCode::kNoSpace);
    TEST_ASSERT_EQUAL_CHAR('!', out[4]);
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_TRUE(extractJsonField(R"({"x":10})", &key, 1, out, 2).error() == ErrorCode::kNoSpace);
    TEST_ASSERT_TRUE(extractJsonField(R"({"x":""})", &key, 1, out, 1).ok());
    TEST_ASSERT_TRUE(extractJsonField(R"({"x":"abc","bad":})", &key, 1, out, 1).error() == ErrorCode::kCorrupted);
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_TRUE(extractJsonField(json, nullptr, 1, out, 1).error() == ErrorCode::kInvalidArgument);
    TEST_ASSERT_TRUE(extractJsonField(json, &key, 0, out, 1).error() == ErrorCode::kInvalidArgument);
    TEST_ASSERT_TRUE(extractJsonField(json, &key, 1, nullptr, 1).error() == ErrorCode::kInvalidArgument);
    TEST_ASSERT_TRUE(extractJsonField(json, &key, 1, out, 0).error() == ErrorCode::kInvalidArgument);
}

void test_input_and_depth_limits() {
    static char padded[kJsonInputBytes + 1];
    std::memset(padded, ' ', sizeof(padded));
    std::memcpy(padded, "[1]", 3);
    check({padded, kJsonInputBytes}, {"0"}, ErrorCode::kOk, "1", JsonKind::kNumber);
    check({padded, sizeof(padded)}, {"0"}, ErrorCode::kResourceExhausted);
    check("[[[[[[[[[[1]]]]]]]]]]", {"0","0","0","0","0","0","0","0","0","0"},
          ErrorCode::kOk, "1", JsonKind::kNumber);
    check(R"({"x":1,"y":[[[[[[[[[[]]]]]]]]]]})", {"x"}, ErrorCode::kResourceExhausted);
    check("{}", {"0","0","0","0","0","0","0","0","0","0","0"}, ErrorCode::kResourceExhausted);
}

void test_duplicate_scope_and_full_key_matching() {
    check(R"({"a":1,"a":2,"ab":3})", {"ab"}, ErrorCode::kOk, "3", JsonKind::kNumber);
    check(R"({"ab":1,"ab":2})", {"a"}, ErrorCode::kNotFound);
}

void test_number_and_token_boundaries() {
    check(R"({"n":1e-05,"b":false})", {"n"}, ErrorCode::kOk, "1e-05", JsonKind::kNumber);
    for (const char* bad : {R"({"x":-})", R"({"x":-01})", R"({"x":+1})", R"({"x":1e})",
                            R"({"x":0x1})", R"({"x":null0})", "{1:2}"}) {
        check(bad, {"x"}, ErrorCode::kCorrupted);
    }
}

void test_utf8_escape_and_nul_boundaries() {
    check(R"({"x":"\uD800\uDC00"})", {"x"}, ErrorCode::kOk, "\xf0\x90\x80\x80");
    check("{\"x\":\"\xc2\x80\xdf\xbf\"}", {"x"}, ErrorCode::kOk, "\xc2\x80\xdf\xbf");
    for (const char* bad : {
             R"({"\u0000":1,"x":"ok"})",
             R"({"x":"ok","\uD800\n":1})",
             "{\"x\":\"ok\",\"y\":\"\xe0\x80\x80\"}",
             "{\"x\":\"ok\",\"y\":\"\xf0\x80\x80\x80\"}",
             "{\"x\":\"ok\",\"y\":\"\x80\"}",
         }) {
        check(bad, {"x"}, ErrorCode::kCorrupted);
    }
}

void test_exact_size_path_limit_and_provisional_errors() {
    constexpr char head[] = "{\"s\":\"";
    constexpr char tail[] = "\",\"x\":\"ok\"}";
    static char exact[kJsonInputBytes + 1];
    std::memset(exact, 'a', sizeof(exact));
    std::memcpy(exact, head, sizeof(head) - 1);
    std::memcpy(exact + kJsonInputBytes - (sizeof(tail) - 1), tail, sizeof(tail) - 1);
    check({exact, kJsonInputBytes}, {"x"}, ErrorCode::kOk, "ok");
    exact[kJsonInputBytes] = ' ';
    check({exact, sizeof(exact)}, {"x"}, ErrorCode::kResourceExhausted);

    check(R"({"x":1})", {"x", "a", "a", "a", "a",
                        "a", "a", "a", "a", "a"}, ErrorCode::kNotFound);
    check(R"({"x":[1],"bad":})", {"x"}, ErrorCode::kCorrupted);

    const std::string_view key = "x";
    char small[2] = {'?', '?'};
    const auto shortResult = extractJsonField(R"({"x":"abcdef","bad":})", &key, 1, small, sizeof(small));
    TEST_ASSERT_EQUAL_INT(int(ErrorCode::kCorrupted), int(shortResult.error()));
    TEST_ASSERT_EQUAL_STRING("", small);

    char invalidOut[4] = "abc";
    const auto invalid = extractJsonField(R"({"x":1})", nullptr, 1, invalidOut, sizeof(invalidOut));
    TEST_ASSERT_EQUAL_INT(int(ErrorCode::kInvalidArgument), int(invalid.error()));
    TEST_ASSERT_EQUAL_STRING("", invalidOut);
}

}  // namespace

void setUp() {}
void tearDown() {}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_path_is_local_and_skips_unrelated_values);
    RUN_TEST(test_array_index_cannot_wrap_or_match_another_branch);
    RUN_TEST(test_decoded_keys_and_utf8);
    RUN_TEST(test_invalid_input_never_releases_a_partial_match);
    RUN_TEST(test_explicit_lengths_and_output_capacity);
    RUN_TEST(test_input_and_depth_limits);
    RUN_TEST(test_duplicate_scope_and_full_key_matching);
    RUN_TEST(test_number_and_token_boundaries);
    RUN_TEST(test_utf8_escape_and_nul_boundaries);
    RUN_TEST(test_exact_size_path_limit_and_provisional_errors);
    return UNITY_END();
}
