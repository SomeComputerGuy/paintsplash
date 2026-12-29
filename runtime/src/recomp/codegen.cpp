#include "codegen.h"

#include <llvm/Analysis/ValueTracking.h>
#include <llvm/Bitcode/BitcodeReader.h>
#include <llvm/Bitcode/BitcodeWriter.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/KnownBits.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Transforms/IPO/AlwaysInliner.h>
#include <llvm/Transforms/InstCombine/InstCombine.h>
#include <llvm/Transforms/Scalar/InstSimplifyPass.h>
#include <llvm/Transforms/Scalar/SimplifyCFG.h>

#include <algorithm>
#include <ctime>
#include <mutex>

#include "emit.h"
#include "locals.h"
#include "target.h"

namespace recomp {

namespace {
struct SingleBitsPass : llvm::PassInfoMixin<SingleBitsPass> {
    bool finalize;
    bool hasFma;
    SingleBitsPass(bool finalize = false, bool hasFma = false) : finalize(finalize), hasFma(hasFma) {}
    static bool fits_float(const llvm::ConstantFP* c) {
        llvm::APFloat f = c->getValueAPF();
        bool lost = false;
        return c->getType()->isDoubleTy() && f.convert(llvm::APFloat::IEEEsingle(), llvm::APFloat::rmNearestTiesToEven, &lost) == llvm::APFloat::opOK && !lost;
    }
    static bool single(llvm::Value* v, llvm::SmallPtrSetImpl<llvm::Value*>& seen, int depth) {
        using namespace llvm;
        if (auto* e = dyn_cast<FPExtInst>(v)) return e->getSrcTy()->getScalarType()->isFloatTy();
        if (auto* c = dyn_cast<ConstantFP>(v)) return fits_float(c);
        if (auto* c = dyn_cast<Constant>(v); c && c->getType()->isVectorTy()) {
            auto* vt = cast<FixedVectorType>(c->getType());
            for (unsigned k = 0; k < vt->getNumElements(); k++) {
                Constant* el = c->getAggregateElement(k);
                if (!el || !(isa<UndefValue>(el) || (isa<ConstantFP>(el) && fits_float(cast<ConstantFP>(el)))))
                    return false;
            }
            return true;
        }
        if (depth > 6) return false;
        if (!seen.insert(v).second) return true;
        if (auto* p = dyn_cast<PHINode>(v)) {
            for (Value* in : p->incoming_values())
                if (!single(in, seen, depth + 1)) return false;
            return true;
        }
        if (auto* s = dyn_cast<SelectInst>(v)) return single(s->getTrueValue(), seen, depth + 1) && single(s->getFalseValue(), seen, depth + 1);
        if (auto* u = dyn_cast<UnaryOperator>(v)) return u->getOpcode() == Instruction::FNeg && single(u->getOperand(0), seen, depth + 1);
        if (auto* c = dyn_cast<CallInst>(v)) {
            if (c->getIntrinsicID() == Intrinsic::fabs) return single(c->getArgOperand(0), seen, depth + 1);
            const StringRef callee = c->getCalledFunction() ? c->getCalledFunction()->getName() : "";
            return callee == "ppc_lfs_nan";
        }
        if (auto* e = dyn_cast<ExtractElementInst>(v)) return single(e->getVectorOperand(), seen, depth + 1);
        if (auto* e = dyn_cast<InsertElementInst>(v))
            return single(e->getOperand(0), seen, depth + 1) && single(e->getOperand(1), seen, depth + 1);
        if (auto* sv = dyn_cast<ShuffleVectorInst>(v))
            return single(sv->getOperand(0), seen, depth + 1) && single(sv->getOperand(1), seen, depth + 1);
        if (isa<PoisonValue>(v) || isa<UndefValue>(v)) return true;
        if (auto* b = dyn_cast<BitCastInst>(v); b && b->getSrcTy()->isIntegerTy(64)) {
            KnownBits k = computeKnownBits(b->getOperand(0), SimplifyQuery(b->getModule()->getDataLayout()));
            return k.Zero.countr_one() >= 29 && (k.One.getZExtValue() >> 52 & 0x7FF) == 0x7FF;
        }
        return false;
    }
    static bool is_float(llvm::Value* v, llvm::SmallPtrSetImpl<llvm::Value*>& seen) {
        using namespace llvm;
        if (auto* e = dyn_cast<FPExtInst>(v)) return e->getSrcTy()->getScalarType()->isFloatTy();
        if (auto* c = dyn_cast<ConstantFP>(v)) return !c->isNaN() && single(v, seen, 0);
        if (auto* c = dyn_cast<Constant>(v); c && c->getType()->isVectorTy()) {
            auto* vt = cast<FixedVectorType>(c->getType());
            for (unsigned k = 0; k < vt->getNumElements(); k++) {
                Constant* el = c->getAggregateElement(k);
                if (!el || !(isa<UndefValue>(el) || (isa<ConstantFP>(el) && !cast<ConstantFP>(el)->isNaN() && fits_float(cast<ConstantFP>(el)))))
                    return false;
            }
            return true;
        }
        if (isa<PoisonValue>(v)) return true;
        if (seen.size() > 32) return false;
        if (!seen.insert(v).second) return true;
        if (auto* s = dyn_cast<SelectInst>(v)) return is_float(s->getTrueValue(), seen) && is_float(s->getFalseValue(), seen);
        if (auto* u = dyn_cast<UnaryOperator>(v)) return u->getOpcode() == Instruction::FNeg && is_float(u->getOperand(0), seen);
        if (auto* c = dyn_cast<CallInst>(v); c && c->getIntrinsicID() == Intrinsic::fabs) return is_float(c->getArgOperand(0), seen);
        if (auto* e = dyn_cast<ExtractElementInst>(v)) return is_float(e->getVectorOperand(), seen);
        if (auto* e = dyn_cast<InsertElementInst>(v)) return is_float(e->getOperand(0), seen) && is_float(e->getOperand(1), seen);
        if (auto* e = dyn_cast<ShuffleVectorInst>(v)) return is_float(e->getOperand(0), seen) && is_float(e->getOperand(1), seen);
        auto* p = dyn_cast<PHINode>(v);
        if (!p) return false;
        return all_of(p->incoming_values(), [&](Value* in) { return is_float(in, seen); });
    }
    static llvm::Value* as_float(llvm::Value* v, llvm::Instruction* use, llvm::DenseMap<llvm::Value*, llvm::Value*>& done) {
        using namespace llvm;
        Type* ty = v->getType()->getWithNewType(Type::getFloatTy(v->getContext()));
        if (auto* e = dyn_cast<FPExtInst>(v)) return e->getOperand(0);
        if (auto it = done.find(v); it != done.end()) return it->second;
        if (auto* p = dyn_cast<PHINode>(v)) {
            auto* n = PHINode::Create(ty, p->getNumIncomingValues(), "", p->getIterator());
            done[v] = n;
            for (unsigned k = 0; k < p->getNumIncomingValues(); k++)
                n->addIncoming(as_float(p->getIncomingValue(k), p->getIncomingBlock(k)->getTerminator(), done), p->getIncomingBlock(k));
            return n;
        }
        if (isa<Constant>(v)) return IRBuilder<>(use).CreateFPTrunc(v, ty);
        auto* i = dyn_cast<Instruction>(v);
        IRBuilder<> b(use);
        if (i && !i->isTerminator()) b.SetInsertPoint(i->getParent(), std::next(i->getIterator()));
        if (auto* e = dyn_cast<ExtractElementInst>(v)) return done[v] = b.CreateExtractElement(as_float(e->getVectorOperand(), e, done), e->getIndexOperand());
        if (auto* e = dyn_cast<InsertElementInst>(v)) {
            Value* to = as_float(e->getOperand(0), e, done);
            return done[v] = b.CreateInsertElement(to, as_float(e->getOperand(1), e, done), e->getOperand(2));
        }
        if (auto* e = dyn_cast<ShuffleVectorInst>(v)) {
            Value* lo = as_float(e->getOperand(0), e, done);
            return done[v] = b.CreateShuffleVector(lo, as_float(e->getOperand(1), e, done), e->getShuffleMask());
        }
        if (auto* s = dyn_cast<SelectInst>(v)) {
            Value* t = as_float(s->getTrueValue(), s, done);
            return done[v] = b.CreateSelect(s->getCondition(), t, as_float(s->getFalseValue(), s, done));
        }
        if (auto* u = dyn_cast<UnaryOperator>(v); u && u->getOpcode() == Instruction::FNeg) {
            return done[v] = b.CreateFNeg(as_float(u->getOperand(0), u, done));
        }
        if (auto* c = dyn_cast<CallInst>(v); c && c->getIntrinsicID() == Intrinsic::fabs) {
            return done[v] = b.CreateUnaryIntrinsic(Intrinsic::fabs, as_float(c->getArgOperand(0), c, done));
        }
        return done[v] = b.CreateFPTrunc(v, ty);
    }
    static bool narrow_phis(llvm::Function& f) {
        using namespace llvm;
        SmallVector<FPTruncInst*, 32> cuts;
        for (BasicBlock& b : f)
            for (Instruction& i : b)
                if (auto* t = dyn_cast<FPTruncInst>(&i); t && t->getType()->getScalarType()->isFloatTy()) {
                    Value* op = t->getOperand(0);
                    auto* ci = dyn_cast<CallInst>(op);
                    if (isa<PHINode, SelectInst, UnaryOperator, ExtractElementInst, InsertElementInst, ShuffleVectorInst>(op) ||
                        (ci && ci->getIntrinsicID() == Intrinsic::fabs))
                        cuts.push_back(t);
                }
        DenseMap<Value*, Value*> done;
        bool changed = false;
        for (FPTruncInst* t : cuts) {
            SmallPtrSet<Value*, 16> seen;
            if (!single(t->getOperand(0), seen, 0)) continue;
            t->replaceAllUsesWith(as_float(t->getOperand(0), t, done));
            t->eraseFromParent();
            changed = true;
        }
        return changed;
    }
    llvm::PreservedAnalyses run(llvm::Function& f, llvm::FunctionAnalysisManager&) {
        using namespace llvm;
        constexpr uint64_t kLow = 0x1FFFFFFFull;
        bool changed = false;
        for (BasicBlock& b : f)
            for (Instruction& i : make_early_inc_range(b)) {
                if (auto* q = dyn_cast<CallInst>(&i); q && q->getCalledFunction()) {
                    const StringRef asks = q->getCalledFunction()->getName();
                    if (asks == "ppc_has_fma") {
                        q->replaceAllUsesWith(ConstantInt::get(q->getType(), hasFma));
                        q->eraseFromParent();
                        changed = true;
                        continue;
                    }
                    if (asks.starts_with("ppc_is_")) {
                        SmallPtrSet<Value*, 16> seen;
                        Value* v = q->getArgOperand(0);
                        const bool yes = asks.starts_with("ppc_is_float") ? is_float(v, seen) : single(v, seen, 0);
                        if (yes || finalize) {
                            q->replaceAllUsesWith(ConstantInt::get(q->getType(), yes));
                            q->eraseFromParent();
                            changed = true;
                        }
                        continue;
                    }
                }
                auto* bc = dyn_cast<BitCastInst>(&i);
                if (!bc || !bc->getSrcTy()->isDoubleTy() || !bc->getDestTy()->isIntegerTy(64)) continue;
                SmallPtrSet<Value*, 16> seen;
                if (!single(bc->getOperand(0), seen, 0)) continue;
                for (User* u : make_early_inc_range(bc->users())) {
                    auto* a = dyn_cast<BinaryOperator>(u);
                    ConstantInt* c = nullptr;
                    if (!a || a->getOpcode() != Instruction::And || !(c = dyn_cast<ConstantInt>(a->getOperand(1)))) continue;
                    uint64_t m = c->getZExtValue();
                    if ((m | kLow) == ~0ull) a->replaceAllUsesWith(bc);
                    else if ((m & ~kLow) == 0) a->replaceAllUsesWith(ConstantInt::get(a->getType(), 0));
                    else continue;
                    changed = true;
                }
            }
        changed |= narrow_phis(f);
        return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
    }
};
}

static constexpr double kEmitShare = 0.08, kOptimizeShare = 0.44, kPassesPerFunction = 100;

double process_seconds() {
    timespec t;
    return clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t) == 0 ? t.tv_sec + t.tv_nsec / 1e9 : 0;
}

double module_share(const ModuleProgress& p, double seconds) {
    const double from = p.generateFrom, share = p.share;
    if (from <= 0) return share;
    return share + (1 - share) * std::clamp((seconds - from) / (from * (1 - share) / share), 0.0, 0.95);
}

bool compile_module(const Program& prog, const Hooks& hooks, const std::vector<uint32_t>& functions, const std::string& opsBitcode,
                    const std::string& name, const std::string& cpu, const std::string& features, const std::string& tune, int optLevel,
                    const std::string& path, const std::function<bool(const std::string& ir)>& known, EmitStats& st, LocalsStats& ls,
                    ModuleProgress& progress, std::string& err) {
    static std::once_flag init;
    std::call_once(init, [] {
        init_target();
        init_asm_printer();
    });
    const llvm::Triple triple(kTargetTriple);
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (!target) return false;
    llvm::TargetOptions to;
    to.AllowFPOpFusion = llvm::FPOpFusion::Strict;
#ifdef PAINTSPLASH_TARGET_MACOS
    to.MCOptions.EmitDwarfUnwind = llvm::EmitDwarfUnwindType::Always;
#endif
    std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(
        triple, cpu, features, to, llvm::Reloc::PIC_, std::nullopt,
        optLevel >= 3 ? llvm::CodeGenOptLevel::Aggressive : llvm::CodeGenOptLevel::Default));
    std::string ir;
    {
        llvm::LLVMContext ctx;
        std::string e;
        auto m = emit_module(ctx, prog, hooks, functions, opsBitcode, name, st, e);
        if (!m) {
            err = name + ": " + e;
            return false;
        }
        m->setTargetTriple(triple);
        m->setDataLayout(tm->createDataLayout());
        for (llvm::Function& f : *m) {
            if (f.isDeclaration()) continue;
            if (!tune.empty() && tune != "generic") f.addFnAttr("tune-cpu", tune);
            f.addFnAttr("prefer-vector-width", "256");
            f.addFnAttr("min-legal-vector-width", "0");
            f.setUWTableKind(llvm::UWTableKind::Async);
        }
        std::string verr;
        llvm::raw_string_ostream vs(verr);
        if (llvm::verifyModule(*m, &vs)) {
            err = name + ": invalid IR: " + verr.substr(0, 500);
            return false;
        }
        llvm::raw_string_ostream out(ir);
        llvm::WriteBitcodeToFile(*m, out, true);
    }
    if (known(ir)) return true;
    llvm::LLVMContext ctx;
    auto read = llvm::parseBitcodeFile(llvm::MemoryBufferRef(ir, name), ctx);
    if (!read) {
        err = name + ": " + llvm::toString(read.takeError());
        return false;
    }
    std::unique_ptr<llvm::Module> m = std::move(*read);
    llvm::LoopAnalysisManager lam;
    llvm::FunctionAnalysisManager fam;
    llvm::CGSCCAnalysisManager cgam;
    llvm::ModuleAnalysisManager mam;
    llvm::DenseMap<const llvm::Function*, uint32_t> size;
    uint64_t sizes = 0, passed = 0;
    llvm::PassInstrumentationCallbacks callbacks;
    callbacks.registerBeforeNonSkippedPassCallback([&](llvm::StringRef, llvm::Any ir) {
        auto* f = llvm::any_cast<const llvm::Function*>(&ir);
        if (!f || !sizes) return;
        passed += size.lookup(*f);
        progress.share = kEmitShare + kOptimizeShare * std::min(1.0, passed / (kPassesPerFunction * sizes));
    });
    llvm::PipelineTuningOptions pto;
    pto.LoopVectorization = true;
    pto.LoopInterleaving = true;
    pto.SLPVectorization = true;
    const bool hasFma = tm->getTargetTriple().isAArch64() || tm->getTargetFeatureString().contains("+fma");
    llvm::PassBuilder pb(tm.get(), pto, std::nullopt, &callbacks);
    pb.registerPeepholeEPCallback([hasFma](llvm::FunctionPassManager& fpm, llvm::OptimizationLevel) { fpm.addPass(SingleBitsPass(false, hasFma)); });
    pb.registerOptimizerLastEPCallback([hasFma](llvm::ModulePassManager& mpm, llvm::OptimizationLevel, llvm::ThinOrFullLTOPhase) {
        llvm::FunctionPassManager fpm;
        fpm.addPass(SingleBitsPass(true, hasFma));
        fpm.addPass(llvm::SimplifyCFGPass());
        fpm.addPass(llvm::InstCombinePass());
        mpm.addPass(llvm::createModuleToFunctionPassAdaptor(std::move(fpm)));
    });
    pb.registerModuleAnalyses(mam);
    pb.registerCGSCCAnalyses(cgam);
    pb.registerFunctionAnalyses(fam);
    pb.registerLoopAnalyses(lam);
    pb.crossRegisterProxies(lam, fam, cgam, mam);
    {
        llvm::ModulePassManager mpm;
        mpm.addPass(llvm::AlwaysInlinerPass());
        mpm.addPass(llvm::createModuleToFunctionPassAdaptor(llvm::InstSimplifyPass()));
        mpm.run(*m, mam);
    }
    localize_registers(*m, locals_options(), ls);
    for (const llvm::Function& f : *m)
        if (!f.isDeclaration()) sizes += size[&f] = f.getInstructionCount();
    pb.buildPerModuleDefaultPipeline(optLevel >= 3 ? llvm::OptimizationLevel::O3 : llvm::OptimizationLevel::O2).run(*m, mam);
    std::error_code ec;
    llvm::raw_fd_ostream out(path, ec, llvm::sys::fs::OF_None);
    llvm::legacy::PassManager cg;
    if (ec || tm->addPassesToEmitFile(cg, out, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        err = "cannot write " + path;
        return false;
    }
    progress.share = kEmitShare + kOptimizeShare;
    progress.generateFrom = process_seconds();
    cg.run(*m);
    return true;
}

}
