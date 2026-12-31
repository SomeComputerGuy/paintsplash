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
constexpr uint32_t kFewestRays = 6, kFewestThings = 8;

// The game waits for every worker at the end of a pass, also for one that has not woken yet and will find nothing left
// (up to 0.5 ms). Now whoever comes first takes the job: a worker, or the waiting thread, which then runs it itself.
// Of the nine layers of a picture in Port Prisma seven have at most seven things, a few microseconds of work: those wake nobody.
// The word at +0x48 of the worker (a free place in its first OSEvent): 0 taken, 1 offered, 2 offered to the worker only, 3 the worker ends, 4 called off.
// Characters are done carriers first: before each of the three steps the game's threads meet (counter at 0x10(r1)). A worker that
// has not begun is not waited for there either: its job is called off and its three meetings are counted at once.
constexpr char kJoinAsm[] = R"ASM(
_Managers = 0x%08X
_ModelsShared:
lwz r5, 0x34(r30)
b _LayerShared
_DrawsShared:
lwz r5, 0x34(r27)
_LayerShared:
lis r6, _Managers@ha
lwz r6, _Managers@l(r6)
lbz r6, 1(r6)
cmpwi r6, 0
beq _LayerSubmit
li r6, %u
mtctr r6
lwz r5, 0(r5)
_LayerThing:
cmpwi r5, 0
beqlr
lwz r5, 4(r5)
bdnz _LayerThing
_LayerSubmit:
b 0x%08X
_JobInit:
stw r0, 0x20(r31)
stw r0, 0x48(r31)
blr
_JobOffer:
lis r12, _Managers@ha
lwz r12, _Managers@l(r12)
lbz r12, 1(r12)
li r0, 2
cmpwi r12, 0
beq _JobOffered
li r0, 1
_JobOffered:
addi r12, r30, 0x48
lwarx r11, 0, r12
stwcx. r0, 0, r12
bne _JobOffered
addi r3, r30, 0x2C
blr
_JobStop:
li r0, 3
stw r0, 0x48(r31)
addi r3, r31, 0x2C
blr
_JobTake:
addi r12, r31, 0x48
_JobTakeAgain:
lwarx r11, 0, r12
cmpwi cr1, r11, 0
li r0, 0
beqlr cr1
cmpwi cr1, r11, 4
beqlr cr1
cmpwi r11, 3
beqlr
stwcx. r0, 0, r12
bne _JobTakeAgain
lwz r0, 0x20(r31)
blr
_JobJoin:
addi r12, r3, 0x48
_JobJoinAgain:
lwarx r11, 0, r12
cmpwi cr1, r11, 4
beq cr1, _JobMine
cmpwi r11, 1
bne _JobRuns
_JobMine:
li r10, 0
stwcx. r10, 0, r12
bne _JobJoinAgain
mflr r0
stwu r1, -0x10(r1)
stw r0, 0x14(r1)
stw r31, 0xC(r1)
mr r31, r3
beq cr1, _JobOver
lwz r11, 0(r31)
lwz r12, 0xC(r11)
mtctr r12
bctrl
_JobOver:
li r0, 0
stw r0, 0x20(r31)
addi r3, r31, 0x50
bl import.coreinit.OSSignalEvent
lwz r0, 0x14(r1)
mtlr r0
lwz r31, 0xC(r1)
addi r1, r1, 0x10
blr
_JobRuns:
addi r3, r3, 0x50
b import.coreinit.OSWaitEvent
_ActorsMeet:
lwz r8, 0x10(r1)
cmplw r8, r9
bgelr
lwz r5, 0(r28)
addi r5, r5, 0x4C
lwarx r7, 0, r5
cmpwi r7, 1
bnelr
li r7, 4
stwcx. r7, 0, r5
bne _ActorsMeet
addi r8, r8, 3
stw r8, 0x10(r1)
blr
)ASM";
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
    snprintf(text, sizeof text, kJoinAsm, (uint32_t)release::Data{0x100B5ECC}, kFewestThings, submit);
    out += text;
    snprintf(text, sizeof text, "0x%08X = bla _JobInit\n0x%08X = bla _JobStop\n0x%08X = bla _JobTake\n0x%08X = bla _JobTake\n0x%08X = bla _JobOffer\n0x%08X = b _JobJoin\n",
             release::code(0x0263A12C), release::code(0x0263A23C), release::code(0x0263A084), release::code(0x0263A0B8), release::code(0x0263A2F8), wait);
    out += text;
    snprintf(text, sizeof text, "0x%08X = bla _ActorsMeet\n", release::code(0x0228D0C8));
    out += text;
    // a worker that comes too late waits again in the game's own place, not in ours: save states keep where a thread waits
    snprintf(text, sizeof text, "0x%08X = beq 0x%08X\n0x%08X = beq cr1, 0x%08X\n0x%08X = b 0x%08X\n", release::code(0x0263A08C), release::code(0x0263A0C4),
             release::code(0x0263A0C4), release::code(0x0263A0B0), release::code(0x0263A0C8), release::code(0x0263A0CC));
    out += text;
    snprintf(text, sizeof text, "0x%08X = bla _ModelsShared\n0x%08X = bla _ModelsShared\n0x%08X = bla _ModelsShared\n0x%08X = bla _DrawsShared\n0x%08X = bla _DrawsShared\n",
             release::code(0x02379968), release::code(0x023799B8), release::code(0x02379AB8), release::code(0x02379CB4), release::code(0x02379D08));
    out += text;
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
