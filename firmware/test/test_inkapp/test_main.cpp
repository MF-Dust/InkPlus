#include <unity.h>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include "inkapp_program.h"
#include "inkapp_host.h"

using namespace runtime::inkapp;
using core::Action;
using Effect = Program::Effect;

namespace {

struct Source : core::IReadStream {
    explicit Source(const std::string& s) : bytes(s) {}
    uint32_t size() const override { return bytes.size(); }
    size_t readAt(uint32_t offset, uint8_t* dst, size_t size) const override {
        if (offset + size > bytes.size()) return 0;
        std::memcpy(dst, bytes.data() + offset, size);
        return size;
    }
    const std::string& bytes;
};

std::string example(const char* file) {
    std::ifstream input(std::string("../examples/inkapp-v2/") + file, std::ios::binary);
    TEST_ASSERT_TRUE(input.is_open());
    return {std::istreambuf_iterator<char>(input), {}};
}

std::string change(std::string s, const char* from, const char* to) {
    const auto pos = s.find(from);
    TEST_ASSERT_NOT_EQUAL(std::string::npos, pos);
    return s.replace(pos, std::strlen(from), to);
}

void expect(const Program& p, const char* expected, unsigned index = 0) {
    char line[100];
    p.formatLine(index, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING(expected, line);
}

// No VFS, clock or network: only explicitly supplied replies can complete a request.
struct Host : IHost {
    Session session{17, 0xff, {3072, sizeof(Program), 16, 4, 32, 2, 128, 512, 512, 1024, 10000}};
    Ticket last{}, cancelled{};
    Reply reply{};
    std::string saved;
    unsigned calls = 0, closed = 0;
    Code accept = Code::kOk;
    Session info() const override { return session; }
    Code submit(Ticket t) {
        TEST_ASSERT_EQUAL_UINT32(session.id, t.session);
        ++calls;
        last = t;
        return accept;
    }
    Code fsStat(Ticket t, const FsStat&) override { return submit(t); }
    Code fsList(Ticket t, const FsList&) override { return submit(t); }
    Code fsRead(Ticket t, const FsRead& r) override {
        TEST_ASSERT_TRUE(std::string(r.path.data, r.path.size) == "data:/notice.txt");
        TEST_ASSERT_EQUAL_UINT32(256, r.length);
        return submit(t);
    }
    Code fsWrite(Ticket t, const FsWrite& w) override {
        TEST_ASSERT_TRUE(w.replace);
        saved.assign(reinterpret_cast<const char*>(w.data.data), w.data.size);
        return submit(t);
    }
    Code fsMkdir(Ticket t, const FsMkdir&) override { return submit(t); }
    Code fsMove(Ticket t, const FsMove&) override { return submit(t); }
    Code fsRemove(Ticket t, const FsRemove&) override { return submit(t); }
    Code httpRequest(Ticket t, const HttpRequest& r) override {
        TEST_ASSERT_TRUE(r.method == Method::kGet);
        TEST_ASSERT_EQUAL_UINT32(1, r.headers.size);
        TEST_ASSERT_EQUAL_UINT32(8000, r.timeoutMs);
        return submit(t);
    }
    Code timerAfter(Ticket t, const TimerAfter& r) override {
        TEST_ASSERT_EQUAL_UINT32(25, r.delayMs);
        return submit(t);
    }
    Reply poll() override { Reply result = reply; reply = {}; return result; }
    Code cancel(Ticket t) override { cancelled = t; return Code::kOk; }
    void close() override { ++closed; }
    void finish(const char* data, unsigned status = 0) {
        reply = {};
        reply.ticket = last;
        reply.status = status;
        reply.size = std::strlen(data);
        reply.data = {reinterpret_cast<const uint8_t*>(data), reply.size};
    }
};

const char* timer = R"({"format":"INKAPP 2.0","id":"org.test","name":"Test","version":"1.0.0",
 "requires":[],"optional":["timer"],"origins":[],"minimum":{},"vars":{"x":"ready","ms":25},
 "pages":{"p":["{x}"]},"start":"p","on":{
 "next":[{"op":"timer.after","as":"t","args":{"delayMs":"$ms"}}],
 "prev":[{"op":"cancel","as":"t"}],"done:t":[{"op":"set","var":"x","value":"done"}],
 "fail:t":[{"op":"set","var":"x","value":"$reply.code"}]}})";

const char* jsonDoc = R"({"format":"INKAPP 2.1","id":"org.test","name":"Test","version":"1.0.0",
 "requires":["data.read"],"optional":[],"origins":[],"minimum":{},"vars":{"x":"ready","old":"","raw":""},
 "pages":{"p":["{x}","{old}","{raw}"]},"start":"p","on":{
 "next":[{"op":"fs.read","as":"r","args":{"path":"data:/notice.txt","offset":0,"length":256}}],
 "ok":[],"done:r":[{"op":"json.get","var":"x","path":["rows","0","$key"]}],"fail:r":[]}})";

void test_json_get_version_and_preflight() {
    Host host;
    Program p;
    const auto doc = change(jsonDoc, "\"next\"", "\"start\"");
    auto reject = [&](const std::string& bad) {
        ++host.session.id;
        TEST_ASSERT_FALSE(p.load(Source(bad), &host).ok());
        TEST_ASSERT_FALSE(p.active() || p.pending());
        TEST_ASSERT_EQUAL_UINT(0, host.calls);
    };
    TEST_ASSERT_TRUE(p.load(Source(change(jsonDoc, "2.1", "2.2")), &host).ok());
    p.close();
    reject(change(doc, "2.1", "2.0"));
    reject(change(doc, "2.1", "2.3"));
    TEST_ASSERT_TRUE(p.status().code == core::ErrorCode::kUnsupported);
    for (const char* path : {"[]", "[0]", "[true]", "[[]]", "\"$x\"", "{}",
                             R"(["0","1","2","3","4","5","6","7","8","9","10"])"}) {
        reject(change(doc, R"(["rows","0","$key"])", path));
    }
    reject(change(doc, R"("var":"x")", R"("var":"missing")"));
    reject(change(doc, R"("path":)", R"("value":"$reply.data","path":)"));
    for (const char* event : {"\"ok\":[", "\"fail:r\":["}) {
        reject(change(doc, event, (std::string(event) + R"({"op":"json.get","var":"x","path":["x"],"when":[0,"eq",1]})").c_str()));
    }
}

void test_json_get_reply_lifetime_aliases_and_scalar_text() {
    Host host;
    Program p;
    auto doc = change(jsonDoc, R"("done:r":[)", R"("done:r":[
        {"op":"set","var":"old","value":"$x"},
        {"op":"json.get","var":"raw","path":["missing"],"when":[0,"eq",1]},
        {"op":"json.get","var":"raw","path":["rows","0","$key"]},)");
    doc = change(doc, R"(}],"fail:r")", R"(},
        {"op":"utf8","var":"raw","value":"$reply.data"}],"fail:r")");
    TEST_ASSERT_TRUE(p.load(Source(doc), &host).ok());
    std::string previous = "ready";
    for (unsigned i = 0; i < 80; ++i) {
        const char* values[] = {R"("\u4e2d\ud83d\ude00")", "-1.20E+03", "false", "null"};
        const char* expected[] = {"中😀", "-1.20E+03", "false", "null"};
        std::string body = std::string(R"({"rows":[{"$key":)") + values[i % 4] + "}]}";
        p.handle(Action::kNext);
        host.finish(body.c_str());
        TEST_ASSERT_TRUE(p.tick() == Effect::kRedraw);
        expect(p, expected[i % 4]);
        expect(p, previous.c_str(), 1);
        expect(p, body.c_str(), 2);
        previous = expected[i % 4];
    }
}

void test_json_get_failure_stops_before_later_instructions() {
    using core::ErrorCode;
    Host host;
    Program p;
    auto doc = change(jsonDoc, R"("done:r":[)", R"("done:r":[{"op":"set","var":"old","value":"$x"},)");
    doc = change(doc, R"(}],"fail:r")", R"(},
        {"op":"fs.stat","as":"late","args":{"path":"data:/notice.txt"}}],"done:late":[],"fail:late":[],"fail:r")");
    const auto fail = [&](const char* body, ErrorCode error) {
        const unsigned before = host.calls;
        ++host.session.id;
        TEST_ASSERT_TRUE(p.load(Source(doc), &host).ok());
        p.handle(Action::kNext);
        host.finish(body);
        TEST_ASSERT_TRUE(p.tick() == Effect::kError);
        TEST_ASSERT_TRUE(p.status().code == error);
        TEST_ASSERT_EQUAL_STRING("done:r", p.eventName());
        TEST_ASSERT_EQUAL_UINT(2, p.status().detail);
        TEST_ASSERT_EQUAL_UINT(before + 1, host.calls);
        TEST_ASSERT_FALSE(p.active() || p.pending());
    };
    fail("{}", ErrorCode::kNotFound);
    fail(R"({"rows":[{"$key":[]} ]})", ErrorCode::kUnsupported);
    fail(R"({"rows":[{"$key":"ok"}],"tail":})", ErrorCode::kCorrupted);
    fail(R"({"rows":[{"$key":"ok","$key":1}]})", ErrorCode::kCorrupted);

    // A full reply fits, but its repeated results may not. Never truncate a value.
    std::string repeated;
    for (int i = 0; i < 13; ++i) repeated += R"({"op":"json.get","var":"x","path":["rows","0","$key"]},)";
    ++host.session.id;
    TEST_ASSERT_TRUE(p.load(Source(change(jsonDoc, R"("done:r":[)", ("\"done:r\":[" + repeated).c_str())), &host).ok());
    p.handle(Action::kNext);
    const auto body = std::string(R"({"rows":[{"$key":")") + std::string(220, 'a') + R"("}]})";
    host.finish(body.c_str());
    TEST_ASSERT_TRUE(p.tick() == Effect::kError);
    TEST_ASSERT_TRUE(p.status().code == ErrorCode::kResourceExhausted);
    TEST_ASSERT_TRUE(p.status().detail > 1);
}

void test_timer_deadlines_cancellation_and_limits() {
    ForegroundHost h(9);
    TEST_ASSERT_EQUAL_UINT32(0, h.info().grants);
    TEST_ASSERT_TRUE(h.timerAfter({9, 1}, {1}) == Code::kDenied);
    h.allowTimer();
    TEST_ASSERT_TRUE(h.timerAfter({8, 1}, {1}) == Code::kStale);
    TEST_ASSERT_TRUE(h.timerAfter({9, 0}, {1}) == Code::kStale);
    TEST_ASSERT_TRUE(h.timerAfter({9, 1}, {0}) == Code::kInvalid);
    TEST_ASSERT_TRUE(h.timerAfter({9, 1}, {h.info().limits.timeoutMs + 1}) == Code::kQuota);
    h.advance(UINT32_MAX - 10);
    TEST_ASSERT_TRUE(h.timerAfter({9, 1}, {20}) == Code::kOk);
    TEST_ASSERT_TRUE(h.timerAfter({9, 1}, {1}) == Code::kStale);
    TEST_ASSERT_TRUE(h.timerAfter({9, 2}, {10}) == Code::kOk);
    TEST_ASSERT_TRUE(h.timerAfter({9, 3}, {10}) == Code::kBusy);
    TEST_ASSERT_FALSE(h.ready(2));
    TEST_ASSERT_TRUE(h.ready(3));  // An interpreter-side rejection is ready.
    TEST_ASSERT_EQUAL_UINT32(0, h.poll().ticket.sequence);
    h.advance(9);
    TEST_ASSERT_TRUE(h.cancel({9, 2}) == Code::kOk); // Already complete: success wins.
    auto r = h.poll();
    TEST_ASSERT_TRUE(r.ticket.session == 9 && r.ticket.sequence == 2 && r.code == Code::kOk);
    TEST_ASSERT_TRUE(h.cancel({9, 2}) == Code::kStale);
    TEST_ASSERT_EQUAL_UINT32(1, h.poll().ticket.sequence);
    TEST_ASSERT_EQUAL_UINT32(0, h.poll().ticket.sequence);
    for (uint32_t seq = 3; seq <= 8; ++seq) {
        TEST_ASSERT_TRUE(h.timerAfter({9, seq}, {10}) == Code::kOk);
        TEST_ASSERT_TRUE(h.cancel({8, seq}) == Code::kStale);
        TEST_ASSERT_TRUE(h.cancel({9, seq}) == Code::kOk);
        TEST_ASSERT_TRUE(h.cancel({9, seq}) == Code::kOk);
        r = h.poll();
        TEST_ASSERT_TRUE(r.ticket.sequence == seq && r.code == Code::kCancelled);
        TEST_ASSERT_EQUAL_UINT32(0, h.poll().ticket.sequence);
    }
    TEST_ASSERT_TRUE(h.timerAfter({9, 9}, {1}) == Code::kQuota);
    h.advance(1009);
    TEST_ASSERT_TRUE(h.timerAfter({9, 10}, {ForegroundHost::kMaxDelayMs}) == Code::kOk);
    h.close();
    h.close();
    h.advance(2000000);
    TEST_ASSERT_EQUAL_UINT32(0, h.poll().ticket.sequence);
    TEST_ASSERT_TRUE(h.timerAfter({9, 11}, {1}) == Code::kStale);
    TEST_ASSERT_TRUE(h.cancel({9, 10}) == Code::kStale);
}

void test_prepare_cannot_execute_or_grant_before_consent() {
    ForegroundHost h(4);
    Program p;
    const auto doc = change(change(timer, "\"next\"", "\"start\""),
                            R"("requires":[],"optional":["timer"])", R"("requires":["timer"],"optional":[])");
    TEST_ASSERT_TRUE(p.prepare(Source(doc), &h, ForegroundHost::kTimer).ok());
    TEST_ASSERT_TRUE(p.prepared() && !p.active() && !p.pending());
    TEST_ASSERT_TRUE(p.required() == ForegroundHost::kTimer);
    TEST_ASSERT_TRUE(p.handle(Action::kNext) == Effect::kNone);
    expect(p, "");
    TEST_ASSERT_FALSE(p.start().ok());
    TEST_ASSERT_FALSE(p.active() || p.prepared() || p.pending());
    TEST_ASSERT_EQUAL_UINT32(0, h.info().id);
    ForegroundHost bad(5);
    const char* call = R"({"op":"timer.after","as":"t","args":{"delayMs":1}})";
    const std::string second = std::string("\"prev\":[") + call + ",";
    TEST_ASSERT_FALSE(p.prepare(Source(change(doc, "\"prev\":[", second.c_str())), &bad, ForegroundHost::kTimer).ok());
    TEST_ASSERT_FALSE(p.prepared());
    TEST_ASSERT_FALSE(p.start().ok());
}

void test_pomodoro_two_phases_and_pause() {
    ForegroundHost h(1);
    Program p;
    const auto doc = example("pomodoro.inkapp");
    TEST_ASSERT_TRUE(p.prepare(Source(doc), &h, ForegroundHost::kTimer).ok());
    h.allowTimer();
    TEST_ASSERT_TRUE(p.start().ok());
    TEST_ASSERT_FALSE(p.start().ok());
    expect(p, "Focus - 25 min", 1);
    p.handle(Action::kNext);
    p.handle(Action::kNext);
    TEST_ASSERT_EQUAL_UINT8(1, p.pendingCount());
    uint32_t now = 0;
    auto beat = [&]() {
        h.advance(now + 4999);
        TEST_ASSERT_TRUE(p.tick() == Effect::kNone);
        h.advance(now += 5000);
        return p.tick();
    };
    for (int i = 0; i < 11; ++i) TEST_ASSERT_TRUE(beat() == Effect::kNone);
    p.handle(Action::kPrev);
    p.tick();
    expect(p, "Focus - paused");
    TEST_ASSERT_FALSE(p.pending());
    h.advance(now += 120000);
    p.handle(Action::kNext);
    TEST_ASSERT_TRUE(beat() == Effect::kRedraw);
    expect(p, "24 min left", 1);
    for (int i = 0; i < 24 * 12; ++i) beat();
    expect(p, "Break - 5 min", 1);
    TEST_ASSERT_FALSE(p.pending());
    p.handle(Action::kNext);
    for (int i = 0; i < 5 * 12; ++i) beat();
    expect(p, "Focus - 25 min", 1);
    p.handle(Action::kNext);
    h.advance(now += 5000);
    p.handle(Action::kConfirm);
    p.tick();
    expect(p, "Focus - 25 min", 1);
    TEST_ASSERT_FALSE(p.pending());
    p.handle(Action::kNext);
    TEST_ASSERT_TRUE(p.handle(Action::kBack) == Effect::kExit);
    TEST_ASSERT_EQUAL_UINT32(0, h.info().id);
}

void test_local_scoreboard_and_exit() {
    Program p;
    const auto score = example("score.inkapp");
    TEST_ASSERT_TRUE(p.load(Source("\xef\xbb\xbf \n" + score)).ok());
    expect(p, "First to 3");
    p.handle(Action::kNext);
    p.handle(Action::kPrev);
    p.handle(Action::kPrev);
    TEST_ASSERT_TRUE(p.handle(Action::kPrev) == Effect::kRedraw);
    expect(p, "A wins!");
    TEST_ASSERT_TRUE(p.handle(Action::kNext) == Effect::kNone);
    expect(p, "A 3 : 1 B", 1);
    p.handle(Action::kConfirm);
    expect(p, "A 0 : 0 B", 1);
    TEST_ASSERT_TRUE(p.handle(Action::kBack) == Effect::kExit);
    TEST_ASSERT_FALSE(p.active());
    TEST_ASSERT_TRUE(p.load(Source(change(timer, "\"next\":[", "\"start\":[{\"op\":\"exit\"}],\"next\":["))).ok());
    TEST_ASSERT_FALSE(p.active());
}

void test_literal_sharing_and_installation_identity() {
    Document d;
    // "A" and "a" collide in the hint table. Escapes compare after decoding.
    TEST_ASSERT_TRUE(d.parse(Source(R"({"a":["A","\u0041","a",""]})")).ok());
    TEST_ASSERT_EQUAL_STRING("A", d.text(4));
    TEST_ASSERT_EQUAL_UINT(d.offset(4), d.offset(5));
    TEST_ASSERT_EQUAL_STRING("a", d.text(6));
    TEST_ASSERT_EQUAL_STRING("", d.text(7));
    TEST_ASSERT_FALSE(d.parse(Source(R"({"abc":1,"\u0061bc":2})")).ok());

    // Even a repeated literal must not rewind past overwritten source bytes.
    std::string overlap = R"({"a":["repeated","repeated"]})";
    overlap.resize(Document::kSourceBytes - 12, ' ');
    TEST_ASSERT_TRUE(d.parse(Source(overlap)).ok());
    TEST_ASSERT_GREATER_THAN_UINT(12, d.used);

    // The last 32 node slots must work as ordinary nodes, not cache entries.
    std::string full = R"({"x":["first")";
    for (unsigned n = 4; n < Document::kNodes; ++n) full += R"(,"last")";
    TEST_ASSERT_TRUE(d.parse(Source(full + "]}")).ok());
    TEST_ASSERT_EQUAL_UINT(Document::kNodes + 1, d.next(1));
    TEST_ASSERT_EQUAL_STRING("last", d.text(Document::kNodes));
    TEST_ASSERT_TRUE(d.parse(Source(full + R"(,"over"]})")).code == core::ErrorCode::kResourceExhausted);

    const auto notes = example("notes.inkapp");
    const std::string path = "/mnt/mmcblk0p1/" + std::string(192, 'n') + ".inkapp";
    Host host;
    host.session.limits.responseBytes = 96;
    Program app;
    Program::Installation install{path.c_str(), 400, 688, 192};
    TEST_ASSERT_TRUE(app.prepare(Source(notes), &host, ForegroundHost::kData, &install).ok());
    TEST_ASSERT_NOT_NULL(install.bytes);
    TEST_ASSERT_EQUAL_UINT(688, install.scratch);
    TEST_ASSERT_EQUAL_UINT(path.size() + 1 + notes.size(), install.size);
    TEST_ASSERT_EQUAL_MEMORY(path.c_str(), install.bytes, path.size() + 1);
    TEST_ASSERT_EQUAL_MEMORY(notes.data(), install.bytes + path.size() + 1, notes.size());
}

void test_field_lookup_and_decoded_page_names() {
    const auto doc = change(timer, R"("pages":{"p":["{x}"]},"start":"p","on":{)",
        R"("pages":{"start2":["two"],"start":["one"]},"start":"sta\u0072t","on":{"ok":[{"op":"goto","page":"start2"}],)");
    Program p;
    TEST_ASSERT_TRUE(p.load(Source(doc)).ok());
    expect(p, "one");
    TEST_ASSERT_TRUE(p.handle(Action::kConfirm) == Effect::kRedraw);
    expect(p, "two");
}

void test_types_utf8_and_overflow() {
    Program p;
    auto doc = change(timer, "ready", "\\uD83D\\uDE03\\n{ms}");
    doc = change(doc, "{x}", "{{{x}}}");
    TEST_ASSERT_TRUE(p.load(Source(doc)).ok());
    expect(p, "{😃 {ms}}");
    char shortLine[5];
    p.formatLine(0, shortLine, sizeof(shortLine));
    TEST_ASSERT_EQUAL_STRING("{", shortLine);
    doc = change(timer, "\"ready\"", "2147483647");
    doc = change(doc, "\"prev\":[", R"("ok":[{"op":"add","var":"x","value":1}],"prev":[)");
    TEST_ASSERT_TRUE(p.load(Source(doc)).ok());
    TEST_ASSERT_TRUE(p.handle(Action::kConfirm) == Effect::kError);
    TEST_ASSERT_EQUAL_STRING("ok", p.eventName());
    TEST_ASSERT_EQUAL_UINT(1, p.status().detail);
    TEST_ASSERT_FALSE(p.active());
    doc = change(timer, "\"prev\":[", R"("ok":[{"op":"set","var":"x","value":"$$ms"}],"prev":[)");
    TEST_ASSERT_TRUE(p.load(Source(doc)).ok());
    p.handle(Action::kConfirm);
    expect(p, "$ms");
}

void test_reject_before_start() {
    Host host;
    Program p;
    const auto valid = change(timer, "\"next\"", "\"start\"");
    const auto reject = [&](const std::string& doc) {
        ++host.session.id;
        TEST_ASSERT_FALSE(p.load(Source(doc), &host).ok());
        TEST_ASSERT_FALSE(p.active());
        TEST_ASSERT_FALSE(p.pending());
        TEST_ASSERT_EQUAL_UINT(0, host.calls);
    };
    for (const char* bad : {"", "[]", "{", "{\"foo\":null}", "{\"a\":-}", "{\"a\":\"\\u"}) reject(bad);
    reject(valid + "x");
    reject(valid + '\0');
    reject(valid + std::string(Program::kMaxBytes, ' '));
    reject(change(valid, "ready", "\\u0000"));
    reject(change(valid, "ready", "\\udc00"));
    reject(change(valid, "ready", "\\ud800"));
    reject(change(valid, "ready", "\xff"));
    reject(change(valid, "\"x\":", "\"\\u0078\":1,\"x\":"));
    reject(change(valid, "\"timer\"", "\"data.read\""));
    reject(change(valid, "\"done:t\"", "\"done:z\""));
    reject(change(valid, "\"cancel\"", "\"exit\""));
    reject(change(valid, "{x}", "{missing}"));
    reject(change(valid, "25", "025"));
    reject(change(valid, "25", "2147483648"));
    reject(change(valid, "25", "1.5"));
    reject(change(valid, "25", "[[[[[[[[[[[1]]]]]]]]]]]"));
    reject(change(valid, "\"minimum\":{}", "\"minimum\":{\"pages\":17}"));
    reject(change(valid, "\"prev\":[", R"("ok":[{"op":"exit"},{"op":"goto","page":"missing"}],"prev":[)"));
    reject(change(valid, "\"prev\":[", R"("ok":[{"op":"set","var":"x","value":"$reply.code"}],"prev":[)"));
    host.session.limits.stepsPerEvent = 0;
    reject(valid);
}

void test_async_deferred_cancel_stale_and_denied() {
    Host host;
    Program p;
    TEST_ASSERT_TRUE(p.load(Source(timer)).ok());
    p.handle(Action::kNext);
    expect(p, "ready");
    TEST_ASSERT_TRUE(p.tick() == Effect::kRedraw);
    expect(p, "denied");
    TEST_ASSERT_TRUE(p.load(Source(timer), &host).ok());
    p.handle(Action::kNext);
    p.handle(Action::kNext);
    TEST_ASSERT_EQUAL_UINT(1, host.calls);
    const auto old = host.last;
    p.handle(Action::kPrev);
    TEST_ASSERT_EQUAL_UINT(old.sequence, host.cancelled.sequence);
    TEST_ASSERT_TRUE(p.pending());
    host.reply.ticket = old;
    host.reply.code = Code::kCancelled;
    p.tick();
    expect(p, "cancelled");
    ++host.session.id;
    TEST_ASSERT_TRUE(p.load(Source(timer), &host).ok());
    TEST_ASSERT_EQUAL_UINT(1, host.closed);
    p.handle(Action::kNext);
    host.reply.ticket = old;
    TEST_ASSERT_TRUE(p.tick() == Effect::kNone);
    host.reply.ticket = {host.session.id, old.sequence + 1};
    TEST_ASSERT_TRUE(p.tick() == Effect::kNone);
    TEST_ASSERT_TRUE(p.pending());
    host.finish("");
    p.tick();
    expect(p, "done");
    host.accept = Code::kBusy;
    p.handle(Action::kNext);
    expect(p, "done");
    p.tick();
    expect(p, "busy");
    p.close();
    p.close();
    TEST_ASSERT_EQUAL_UINT(2, host.closed);
}

void test_request_slots_rejection_chain_and_quotas() {
    Host host;
    Program p;
    auto doc = change(timer, R"("prev":[)", R"("ok":[{"op":"timer.after","as":"s","args":{"delayMs":25}}],
        "done:s":[],"fail:s":[{"op":"set","var":"x","value":"$reply.code"}],"prev":[)");
    host.session.limits.pending = 1;
    TEST_ASSERT_TRUE(p.load(Source(doc), &host).ok());
    p.handle(Action::kNext);
    p.handle(Action::kConfirm);
    TEST_ASSERT_EQUAL_UINT(1, host.calls);
    host.finish("");
    p.tick();
    expect(p, "busy");
    TEST_ASSERT_TRUE(p.pending());
    p.tick();
    expect(p, "done");
    TEST_ASSERT_FALSE(p.pending());

    // A sequence of immediate rejections must yield on every tick and stop at its budget.
    doc = std::string(timer).substr(0, std::string(timer).find("\"next\""));
    doc += R"("start":[)";
    for (unsigned i = 0; i < 9; ++i) {
        const auto tag = std::to_string(i);
        doc += "{\"op\":\"timer.after\",\"as\":\"t" + tag + "\",\"args\":{\"delayMs\":25}}],";
        doc += "\"done:t" + tag + "\":[],\"fail:t" + tag + "\":[";
    }
    doc += "]}}";
    TEST_ASSERT_TRUE(p.load(Source(doc)).ok());
    for (unsigned i = 0; i < 8; ++i) {
        TEST_ASSERT_TRUE(p.pending());
        TEST_ASSERT_TRUE(p.tick() == Effect::kNone);
    }
    TEST_ASSERT_TRUE(p.tick() == Effect::kError);
    TEST_ASSERT_TRUE(p.status().code == core::ErrorCode::kResourceExhausted);
    TEST_ASSERT_FALSE(p.pending());

    ++host.session.id;
    host.session.limits.timeoutMs = 24;
    TEST_ASSERT_TRUE(p.load(Source(timer), &host).ok());
    p.handle(Action::kNext);
    p.tick();
    expect(p, "quota");
    TEST_ASSERT_EQUAL_UINT(1, host.calls);
}

void test_file_operations_and_grant_boundaries() {
    Host host;
    Program p;
    auto file = change(timer, R"("timer")", R"("data.read","data.write","user.write")");
    for (const char* call : {R"("fs.stat","as":"t","args":{"path":"data:/a"})",
                             R"("fs.list","as":"t","args":{"path":"data:/","cursor":0})",
                             R"("fs.mkdir","as":"t","args":{"path":"data:/dir"})",
                             R"("fs.move","as":"t","args":{"from":"data:/a","to":"data:/b"})",
                             R"("fs.remove","as":"t","args":{"path":"data:/b"})"}) {
        ++host.session.id;
        const auto doc = change(file, R"("timer.after","as":"t","args":{"delayMs":"$ms"})", call);
        TEST_ASSERT_TRUE(p.load(Source(doc), &host).ok());
        const unsigned before = host.calls;
        p.handle(Action::kNext);
        TEST_ASSERT_EQUAL_UINT(before + 1, host.calls);
        host.finish("");
        p.tick();
        expect(p, "done");
    }
    auto move = change(file, R"("timer.after","as":"t","args":{"delayMs":"$ms"})",
                       R"("fs.move","as":"t","args":{"from":"data:/a","to":"user:/b"})");
    TEST_ASSERT_FALSE(p.load(Source(move)).ok());
    TEST_ASSERT_FALSE(p.load(Source(change(move, "user:/b", "data:/../b"))).ok());
    move = change(move, "user:/b", "$x");
    ++host.session.id;
    TEST_ASSERT_TRUE(p.load(Source(change(move, "ready", "user:/b")), &host).ok());
    TEST_ASSERT_TRUE(p.handle(Action::kNext) == Effect::kError);
    TEST_ASSERT_EQUAL_UINT(5, host.calls);
    const auto notice = example("notice.inkapp");
    TEST_ASSERT_FALSE(p.load(Source(change(notice, "example.org/notice.txt", "example.org.invalid/notice.txt")), &host).ok());
    TEST_ASSERT_FALSE(p.load(Source(change(notice, "Accept", "Cookie")), &host).ok());
    TEST_ASSERT_EQUAL_UINT(5, host.calls);
}

void test_notice_with_borrowed_replies_and_without_network() {
    Host host;
    Program p;
    const auto doc = example("notice.inkapp");
    TEST_ASSERT_TRUE(p.load(Source(doc)).code == core::ErrorCode::kUnsupported);
    host.session.grants = capabilityBit(Capability::kDataRead) | capabilityBit(Capability::kDataWrite);
    TEST_ASSERT_TRUE(p.load(Source(doc), &host).ok());
    host.finish("cached");
    p.tick();
    p.handle(Action::kConfirm);
    expect(p, "cached");
    expect(p, "离线模式", 1);
    TEST_ASSERT_EQUAL_UINT(1, host.calls);
    ++host.session.id;
    host.session.grants |= capabilityBit(Capability::kNetHttps);
    TEST_ASSERT_TRUE(p.load(Source(doc), &host).ok());
    host.finish("cached");
    p.tick();
    p.handle(Action::kConfirm);
    host.finish("error", 500);
    p.tick();
    expect(p, "cached");
    TEST_ASSERT_TRUE(host.saved.empty());
    for (unsigned i = 0; i < 20; ++i) {
        p.handle(Action::kConfirm);
        char data[] = "updated";
        host.finish(data, 200);
        TEST_ASSERT_TRUE(p.tick() == Effect::kRedraw);
        data[0] = 'X';
        TEST_ASSERT_EQUAL_STRING("updated", host.saved.c_str());
        expect(p, "updated");
        host.finish("");
        p.tick();
        expect(p, "已更新", 1);
        expect(p, "updated");
    }
    p.handle(Action::kConfirm);
    host.finish("\xff", 200);
    TEST_ASSERT_TRUE(p.tick() == Effect::kError);
    TEST_ASSERT_EQUAL_STRING("done:fetch", p.eventName());
    TEST_ASSERT_FALSE(p.active());
}

}  // namespace

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_json_get_version_and_preflight);
    RUN_TEST(test_json_get_reply_lifetime_aliases_and_scalar_text);
    RUN_TEST(test_json_get_failure_stops_before_later_instructions);
    RUN_TEST(test_timer_deadlines_cancellation_and_limits);
    RUN_TEST(test_prepare_cannot_execute_or_grant_before_consent);
    RUN_TEST(test_pomodoro_two_phases_and_pause);
    RUN_TEST(test_local_scoreboard_and_exit);
    RUN_TEST(test_literal_sharing_and_installation_identity);
    RUN_TEST(test_field_lookup_and_decoded_page_names);
    RUN_TEST(test_types_utf8_and_overflow);
    RUN_TEST(test_reject_before_start);
    RUN_TEST(test_async_deferred_cancel_stale_and_denied);
    RUN_TEST(test_request_slots_rejection_chain_and_quotas);
    RUN_TEST(test_file_operations_and_grant_boundaries);
    RUN_TEST(test_notice_with_borrowed_replies_and_without_network);
    return UNITY_END();
}
