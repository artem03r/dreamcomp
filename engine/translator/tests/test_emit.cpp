#include <string>
#include <vector>

#include "dream/translator/analysis/discover.h"
#include "dream/translator/emit.h"

#include "doctest.h"

using dream::translator::emit_unit;
using dream::translator::EmitOptions;
using dream::translator::FunctionSpec;
using dream::translator::Image;

// The entry interrupt poll runs before the resume switch. On a resumed entry the guest is at
// resume_pc, so that is what SPC must record: with the function entry instead, a task switch taken
// at this poll came back to the entry and re-ran the prologue on the resumed frame's stack
// (Soulcalibur, docs/emitter-design.md "Non-local returns").
TEST_CASE("emit: the entry poll records resume_pc on a resumed entry") {
    Image image;
    image.base = 0x8C010000u;
    // mov #1,r0 ; rts ; nop
    image.bytes = {0x01, 0xE0, 0x0B, 0x00, 0x09, 0x00};
    FunctionSpec f;
    f.entry = 0x8C010000u;
    f.end = 0x8C010006u;
    const auto r = emit_unit(image, {f}, EmitOptions{});
    CHECK(r.source.find("c.pc = resume_pc ? resume_pc : 0x8c010000u; deliver_irq(c, m);") !=
          std::string::npos);
    CHECK(r.source.find("c.pc = 0x8c010000u; deliver_irq(c, m);") == std::string::npos);
}

// A branch targeting another branch's delay slot can be popped from `work` before the owning
// delayed branch is decoded. Evicting the premature delay-slot block keeps the slot label
// unique and preserves fallthrough to pc + 4 without bogus "falls off the end" tail calls.
TEST_CASE("emit: branch to delay slot popped before owning branch does not duplicate label") {
    Image image;
    image.base = 0x8C010000u;
    // 0x8C010000: bra  0x8C010008 ; nop
    // 0x8C010004: bt.s 0x8C01000E ; shlr r0
    // 0x8C010008: bt   0x8C010004
    // 0x8C01000A: bra  0x8C010006 ; nop
    // 0x8C01000E: rts             ; nop
    image.bytes = {
        0x02, 0xA0, 0x09, 0x00,
        0x03, 0x8D, 0x01, 0x40,
        0xFC, 0x89,
        0xFC, 0xAF, 0x09, 0x00,
        0x0B, 0x00, 0x09, 0x00,
    };
    FunctionSpec f;
    f.entry = 0x8C010000u;
    f.end = 0x8C010012u;
    const auto r = emit_unit(image, {f}, EmitOptions{});

    const std::string slot_def = "L_8c010006:";
    std::size_t count = 0;
    std::size_t pos = 0;
    while ((pos = r.source.find(slot_def, pos)) != std::string::npos) {
        ++count;
        pos += slot_def.size();
    }
    CHECK(count == 1);
    CHECK(r.source.find("L_8c010008:") != std::string::npos);
    CHECK(r.source.find("falls off the end of the function range") == std::string::npos);
}

// A branch targeting an unconditional transfer's (jmp @r0) delay slot enters that slot and falls
// through to pc + 4. Discovery must continue past the branch pair instead of truncating the
// function at the delay slot, and emit must also fall through if a function ends right after a
// targeted delay slot.
TEST_CASE("discover+emit: branch into jmp delay slot continues past pc + 4") {
    Image image;
    image.base = 0x8C010000u;
    // 0x8C010000: cmp/eq #0, r0
    // 0x8C010002: bt.s 0x8C010008 ; nop
    // 0x8C010006: jmp @r0         ; add #1, r1 (slot at 0x8C010008)
    // 0x8C01000A: rts             ; nop
    image.bytes = {
        0x00, 0x88,
        0x01, 0x8D, 0x09, 0x00,
        0x2B, 0x40, 0x01, 0x71,
        0x0B, 0x00, 0x09, 0x00,
    };

    dream::translator::DiscoverOptions opts;
    opts.seeds = {0x8C010000u};
    opts.follow_pointers = false;
    opts.aggressive_sweep = false;
    const auto d = dream::translator::discover(image, opts);
    REQUIRE(d.functions.size() == 1);
    CHECK(d.functions[0].entry == 0x8C010000u);
    CHECK(d.functions[0].end == 0x8C01000Eu);

    const auto r = emit_unit(image, dream::translator::to_specs(d), EmitOptions{});
    CHECK(r.source.find("L_8c010008:") != std::string::npos);
    CHECK(r.source.find("L_8c01000a:") != std::string::npos);
    CHECK(r.source.find("rts_target") != std::string::npos);

    // Also verify emit's slot_fallthrough tail-call when a split places the next function at 0x8C01000A.
    FunctionSpec f1{0x8C010000u, 0x8C01000Au, "fn_head"};
    FunctionSpec f2{0x8C01000Au, 0x8C01000Eu, "fn_tail"};
    const auto split = emit_unit(image, {f1, f2}, EmitOptions{});
    CHECK(split.source.find("falls through into the function at 0x8c01000a") != std::string::npos);
    CHECK(split.source.find("fn_tail(c, m); return;") != std::string::npos);
}
