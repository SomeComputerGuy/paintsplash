#include "codegen.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Transforms/IPO/AlwaysInliner.h>
#include <llvm/Transforms/Scalar/InstSimplifyPass.h>

#include <mutex>

#include "emit.h"
#include "locals.h"

namespace recomp {

namespace {
struct SingleBitsPass : llvm::PassInfoMixin<SingleBitsPass> {
    static bool single(llvm::Value* v, llvm::SmallPtrSetImpl<llvm::Value*>& seen, int depth) {
        using namespace llvm;
        if (auto* e = dyn_cast<FPExtInst>(v)) return e->getSrcTy()->getScalarType()->isFloatTy();
        if (auto* c = dyn_cast<ConstantFP>(v)) return (c->getValueAPF().bitcastToAPInt().getZExtValue() & 0x1FFFFFFFull) == 0;
        if (auto* c = dyn_cast<Constant>(v); c && c->getType()->isVectorTy()) {
            auto* vt = cast<FixedVectorType>(c->getType());
            for (unsigned k = 0; k < vt->getNumElements(); k++) {
                Constant* el = c->getAggregateElement(k);
                if (!el || !(isa<UndefValue>(el) || (isa<ConstantFP>(el) && (cast<ConstantFP>(el)->getValueAPF().bitcastToAPInt().getZExtValue() & 0x1FFFFFFFull) == 0)))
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
        if (auto* c = dyn_cast<CallInst>(v))
            if (c->getIntrinsicID() == Intrinsic::fabs) return single(c->getArgOperand(0), seen, depth + 1);
        if (auto* e = dyn_cast<ExtractElementInst>(v)) return single(e->getVectorOperand(), seen, depth + 1);
        if (auto* e = dyn_cast<InsertElementInst>(v))
            return single(e->getOperand(0), seen, depth + 1) && single(e->getOperand(1), seen, depth + 1);
        if (auto* sv = dyn_cast<ShuffleVectorInst>(v))
            return single(sv->getOperand(0), seen, depth + 1) && single(sv->getOperand(1), seen, depth + 1);
        if (isa<PoisonValue>(v) || isa<UndefValue>(v)) return true;
        return false;
    }
    llvm::PreservedAnalyses run(llvm::Function& f, llvm::FunctionAnalysisManager&) {
        using namespace llvm;
        constexpr uint64_t kLow = 0x1FFFFFFFull;
        bool changed = false;
        for (BasicBlock& b : f)
            for (Instruction& i : make_early_inc_range(b)) {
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
        return changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
    }
};
}

bool compile_module(const Program& prog, const Hooks& hooks, const std::vector<uint32_t>& functions, const std::string& opsBitcode,
                    const std::string& name, const std::string& cpu, const std::string& features, const std::string& tune, int optLevel,
                    const std::string& path, EmitStats& st, LocalsStats& ls, std::string& err) {
    static std::once_flag init;
    std::call_once(init, [] {
        LLVMInitializeAArch64TargetInfo();
        LLVMInitializeAArch64Target();
        LLVMInitializeAArch64TargetMC();
        LLVMInitializeAArch64AsmPrinter();
    });
    const std::string triple = "aarch64-unknown-linux-android30";
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (!target) return false;
    llvm::LLVMContext ctx;
    std::string e;
    auto m = emit_module(ctx, prog, hooks, functions, opsBitcode, name, st, e);
    if (!m) {
        err = name + ": " + e;
        return false;
    }
    m->setTargetTriple(triple);
    llvm::TargetOptions to;
    to.AllowFPOpFusion = llvm::FPOpFusion::Strict;
    std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(
        triple, cpu, features, to, llvm::Reloc::PIC_, std::nullopt,
        optLevel >= 3 ? llvm::CodeGenOptLevel::Aggressive : llvm::CodeGenOptLevel::Default));
    m->setDataLayout(tm->createDataLayout());
    for (llvm::Function& f : *m) {
        if (f.isDeclaration()) continue;
        if (!tune.empty() && tune != "generic") f.addFnAttr("tune-cpu", tune);
        f.setUWTableKind(llvm::UWTableKind::Async);
    }
    std::string verr;
    llvm::raw_string_ostream vs(verr);
    if (llvm::verifyModule(*m, &vs)) {
        err = name + ": invalid IR: " + verr.substr(0, 500);
        return false;
    }
    llvm::LoopAnalysisManager lam;
    llvm::FunctionAnalysisManager fam;
    llvm::CGSCCAnalysisManager cgam;
    llvm::ModuleAnalysisManager mam;
    llvm::PassBuilder pb(tm.get());
    pb.registerPeepholeEPCallback([](llvm::FunctionPassManager& fpm, llvm::OptimizationLevel) { fpm.addPass(SingleBitsPass()); });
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
    pb.buildPerModuleDefaultPipeline(optLevel >= 3 ? llvm::OptimizationLevel::O3 : llvm::OptimizationLevel::O2).run(*m, mam);
    std::error_code ec;
    llvm::raw_fd_ostream out(path, ec, llvm::sys::fs::OF_None);
    llvm::legacy::PassManager cg;
    if (ec || tm->addPassesToEmitFile(cg, out, nullptr, llvm::CodeGenFileType::ObjectFile)) {
        err = "cannot write " + path;
        return false;
    }
    cg.run(*m);
    return true;
}

}
