// Work for the game's second worker thread, gfx::dr::Manager(1) (its address + 1 says whether it runs, threads.cpp).
// The game itself shares two drawing passes and both particle passes among three threads when it does.
// The actors stay with two threads: they start scripts, and the script engine keeps one stack for the main thread
// and one for all others.
#include "extra_worker.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "release.h"
#include "runtime.h"

namespace extra_worker {
namespace {
constexpr uint32_t kJob = 0x24, kShared = 0x10, kTester = 0x1CC;  // the job, what it points to, the object that tests rays
constexpr uint32_t kFewestRays = 6;
}

std::string patch() {
    const uint32_t submit = release::code(0x0263A2A0), wait = release::code(0x0263A318);
    std::string room;
    for (uint32_t i = 0; i < (kJob + kShared + kTester) / 16; i++) room += ".int 0, 0, 0, 0\n";
    char text[2048];
    snprintf(text, sizeof text, R"ASM([ExtraWorker]
moduleMatches = 0x7467d6cf, 0xca6b9a52
.origin = codecave
_RaySubmit:
mflr r0
stwu r1, -0x10(r1)
stw r0, 0x14(r1)
lwz r5, 0(r26)
lbz r0, 1(r5)
cmpwi r0, 0
beq _RaySubmitFirst
lwz r0, 0x24(r1)
cmplwi r0, %u
blt _RaySubmitFirst
addi r3, r1, 0x350
lis r4, _RayRoom@ha
addi r4, r4, _RayRoom@l
bl import.paintsplash.OwnRayJob
mr r4, r3
lwz r5, 0(r26)
addi r3, r5, 0x78
bl 0x%08X
_RaySubmitFirst:
lwz r5, 0(r26)
addi r3, r5, 4
addi r4, r1, 0x350
bl 0x%08X
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
blr
_RayWait:
mflr r0
stwu r1, -0x10(r1)
stw r0, 0x14(r1)
bl 0x%08X
lwz r5, 0(r26)
lbz r0, 1(r5)
cmpwi r0, 0
beq _RayWaitDone
lwz r0, 0x24(r1)
cmplwi r0, %u
blt _RayWaitDone
addi r3, r5, 0x78
bl 0x%08X
_RayWaitDone:
lwz r0, 0x14(r1)
mtlr r0
addi r1, r1, 0x10
blr
_RayRoom:
)ASM", kFewestRays, submit, submit, wait, kFewestRays, wait);
    std::string out = text + room;
    // the second drawing pass has two jobs: waking a third thread for it only costs
    snprintf(text, sizeof text, "0x%08X = b 0x%08X\n0x%08X = b 0x%08X\n0x%08X = bla _RaySubmit\n0x%08X = bla _RayWait\n",
             release::code(0x02379AC8), release::code(0x02379B0C), release::code(0x02379B40), release::code(0x02379BA8),
             release::code(0x023F37E0), release::code(0x023F4108));
    return out + text;
}

// A ray test writes where it hit into the object that tests it, so each thread needs its own (the game copies it for its one worker).
HLE(paintsplash, OwnRayJob) {
    const uint32_t job = c->r[3], own = c->r[4], shared = own + kJob, tester = shared + kShared;
    const uint32_t from = ld32(job + 4);
    memcpy(ppc_ptr(own), ppc_ptr(job), kJob);
    memcpy(ppc_ptr(shared), ppc_ptr(from), kShared);
    memcpy(ppc_ptr(tester), ppc_ptr(ld32(from + 4)), kTester);
    st32(own + 4, shared);
    st32(shared + 4, tester);
    ret(c, own);
}

}  // namespace extra_worker
