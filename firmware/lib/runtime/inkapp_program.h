#pragma once

#include "events.h"
#include "inkapp_document.h"
#include "inkapp_host_generated.h"

namespace runtime::inkapp {

class Program : private Document {
public:
    enum class Effect : uint8_t { kNone, kRedraw, kExit, kError };
    static constexpr uint16_t kMaxBytes = kSourceBytes;
    Program() = default;
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;
    ~Program() { close(); }

    // The borrowed host must outlive this run. Even a failed load closes it.
    core::Status load(const core::IReadStream& source, IHost* host = nullptr);
    // Files can validate an offer without executing anything. start() samples
    // the actual grants from the same host after the system prompt.
    struct Installation {
        const char* path;
        uint16_t scratch;
#if defined(INKSLIP_INKAPP_JSON)
        uint16_t partScratch = 0;
        uint8_t partQuota = 0;
#endif
        uint8_t* bytes = nullptr; // path including NUL, raw program, then scratch; valid until close()
        uint16_t size = 0;        // excludes scratch
    };
    core::Status prepare(const core::IReadStream& source, IHost* host, uint32_t offer,
                         Installation* install = nullptr);
    core::Status start();
    bool prepared() const { return page_ && checking_; }
    const char* name() const { return text(find(1, INKSLIP_PSTR("name"))); }
    uint32_t requested() const { return declared_; }
#if defined(INKSLIP_INKAPP_GET)
    // Only the single-origin, GET-only profile may be offered by Files.
    const char* getOrigin() const;
#endif
    uint32_t required() const { return required_; }
    void close();
    bool active() const { return page_ && !checking_; }
    bool pending() const { return pendingCount_ != 0; }
    uint8_t pendingCount() const { return pendingCount_; }
    Effect handle(core::Action action);
    Effect tick();
    uint8_t lineCount() const { return count(page_); }
    void formatLine(uint8_t index, char* out, size_t capacity) const;
    core::Status status() const { return status_; }
    const char* eventName() const { return text(event_); }

private:
    static constexpr unsigned kVars = 12, kPending = 2;
    enum Type : uint8_t { Invalid, Dynamic, Num, Bool, Str, Binary };
    struct Value {
        int64_t n = 0; // Number, boolean or byte offset into pool.
        Id len = 0;
        Type type = Invalid;
        bool accepts(Type expected) const { return type == expected || type == Dynamic; }
    };
    struct Request {
        uint32_t sequence;
        Id label;
        Code code;
    };
    struct Completion {
        Value code, data, name;
        uint32_t size, next;
        uint16_t status;
        bool directory;
#if defined(INKSLIP_INKAPP_JSON)
        Id end; // First free byte after this reply and its extracted values.
#endif
    };

    bool validate();
    bool capabilities(Id list, uint32_t& mask) const;
    bool origins() const;
    bool checkLabels() const;
    Id completion(const char* label, bool success) const;
    int variable(const char* name, size_t length) const;
    Value literal(Id token) const;
    Value value(Id token) const;
    bool condition(Id when, bool& match) const;
    bool line(Id token, char* out, size_t cap, uint16_t* visible = nullptr) const;
    bool step(Id instruction, bool& stop);
    bool jsonGet(Id instruction);
    bool request(Op op, Id label, Id args);
    bool submit(Op op, Id args, Ticket ticket, Code& code);
    bool http(Id args, Ticket ticket, Code& code);
    bool writePart(Id args, Ticket ticket, Code& code);
    bool copyReply(const Reply& reply, Completion& copy);
    Effect dispatch(Id handler, Completion* reply = nullptr);
    Effect fail(core::ErrorCode error);

    IHost* host_ = nullptr;
    Completion* reply_ = nullptr;
    Session session_{};
    Value vars_[kVars];
    Request pending_[kPending + 1]; // One extra slot for a deferred rejection.
    uint32_t declared_ = 0, required_ = 0, sequence_ = 0;
    uint16_t dirtyVars_ = 0;
    Id variables_ = 0, pages_ = 0, handlers_ = 0, page_ = 0, event_ = 0, step_ = 0;
    uint8_t pendingCount_ = 0, failures_ = 0;
    bool checking_ = false, changed_ = false;
    core::Status status_{};
};

}  // namespace runtime::inkapp
