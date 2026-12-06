#include "native_ir.h"

#include "llvm/IR/Intrinsics.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace joyeer::llvmbackend::native {

namespace {
std::vector<const ir::BasicBlock*> emissionOrder(const ir::Function& function) {
    std::unordered_map<ir::BlockId, const ir::BasicBlock*> blocks;
    std::vector<ir::BlockId> roots {function.entry};
    for (const auto& block : function.blocks) {
        blocks.emplace(block.id, &block);
        if (block.id != function.entry) roots.push_back(block.id);
    }
    std::unordered_set<ir::BlockId> visited;
    std::vector<const ir::BasicBlock*> result;
    for (const auto root : roots) {
        if (visited.contains(root)) continue;
        std::vector<std::pair<ir::BlockId, bool>> pending {{root, false}};
        std::vector<const ir::BasicBlock*> postorder;
        while (!pending.empty()) {
            const auto [id, complete] = pending.back();
            pending.pop_back();
            const auto* block = blocks.at(id);
            if (complete) {
                postorder.push_back(block);
                continue;
            }
            if (!visited.insert(id).second) continue;
            pending.emplace_back(id, true);
            auto successors = block->instructions.back().targets;
            for (const auto& arm : block->instructions.back().switchCases) successors.push_back(arm.target);
            for (auto target = successors.rbegin(); target != successors.rend(); ++target) {
                if (!visited.contains(*target)) pending.emplace_back(*target, false);
            }
        }
        result.insert(result.end(), postorder.rbegin(), postorder.rend());
    }
    return result;
}
}

void Builder::emitFunction(const ir::Function& function) {
    currentFunction = &function;
    currentBlock = nullptr;
    activeFunction = functions.at(function.id);
    values.clear();
    operands.clear();
    blocks.clear();
    builder.SetCurrentDebugLocation(nullptr);
    functionDebug(function);
    prologue = llvm::BasicBlock::Create(context(), "entry", activeFunction);
    for (size_t index = 0; index < function.parameters.size(); ++index) {
        const auto& parameter = function.parameters[index];
        auto* argument = activeFunction->getArg(static_cast<unsigned>(index));
        argument->setName("v" + std::to_string(parameter.value.id));
        values.emplace(parameter.value.id, parameter.value);
        operands.emplace(parameter.value.id, argument);
    }
    for (const auto& block : function.blocks) {
        blocks.emplace(block.id, llvm::BasicBlock::Create(context(), "b" + std::to_string(block.id), activeFunction));
        for (const auto& instruction : block.instructions) {
            if (instruction.result.has_value()) values.emplace(instruction.result->id, *instruction.result);
        }
    }
    // Reverse postorder establishes dominating SSA definitions before uses,
    // independently of storage/print order. The verifier checks dominance;
    // iterative traversal also handles loops without recursive host-stack use.
    for (const auto* sourceBlock : emissionOrder(function)) {
        const auto& block = *sourceBlock;
        currentBlock = &block;
        builder.SetInsertPoint(blocks.at(block.id));
        if (block.id == function.entry) {
            for (const auto& binding : function.entryDebugVariableBindings) {
                if (!bindDebug(binding)) {
                    report(DiagnosticId::unsupportedInstruction, {}, "LLVM debug parameter binding failed");
                    return;
                }
            }
        }
        for (const auto& instruction : block.instructions) {
            builder.SetCurrentDebugLocation(location(instruction.debugLocation));
            const auto count = diagnostics.size();
            if (!emitInstruction(instruction)) {
                if (count == diagnostics.size()) {
                    report(DiagnosticId::unsupportedInstruction, instruction.span,
                            std::string("LLVM lowering failed for '") + ir::opcodeName(instruction.opcode) + "'");
                }
                return;
            }
            for (const auto& binding : instruction.debugVariableBindings) {
                if (!bindDebug(binding)) {
                    report(DiagnosticId::unsupportedInstruction, instruction.span, "LLVM debug variable binding failed");
                    return;
                }
            }
        }
    }
    builder.SetInsertPoint(prologue);
    builder.SetCurrentDebugLocation(location(function.debugLocation));
    builder.CreateBr(blocks.at(function.entry));
    currentFunction = nullptr;
    currentBlock = nullptr;
    subprogram = nullptr;
    builder.SetCurrentDebugLocation(nullptr);
}

void Builder::emitNativeExport(const ir::Function& function) {
    auto* entry = declareNativeFunction(function);
    auto* target = functions.at(function.id);
    if (target->hasInternalLinkage()) {
        artificialWrapperDebug(entry, function.debugLocation.has_value() ? function.debugLocation->span.sourceId : 0u);
    } else {
        builder.SetCurrentDebugLocation(nullptr);
    }
    builder.SetInsertPoint(llvm::BasicBlock::Create(context(), "entry", entry));
    std::vector<llvm::Value*> arguments;
    for (auto& argument : entry->args()) arguments.push_back(&argument);
    // The exported C entry is separate from Joyeer's internal calling
    // convention, even when the first scalar slice needs no conversions.
    auto* result = builder.CreateCall(target, arguments);
    if (type(function.resultType).kind == typing::TypeKind::never) builder.CreateUnreachable();
    else if (function.returnsValue) builder.CreateRet(result);
    else builder.CreateRetVoid();
    subprogram = nullptr;
    builder.SetCurrentDebugLocation(nullptr);
}

bool Builder::emitInstruction(const ir::Instruction& instruction) {
    const auto argument = [&](size_t index) { return operand(instruction.operands.at(index)); };
    llvm::Value* result = nullptr;
    const auto resultType = [&]() { return llvmType(instruction.result->type); };
    using Opcode = ir::Opcode;
    switch (instruction.opcode) {
        case Opcode::literal:
            // A `Void` literal is the unit value; the others are integers of the result's width.
            result = type(instruction.result->type).kind == typing::TypeKind::voidType
                    ? llvm::Constant::getNullValue(resultType())
                    : llvm::ConstantInt::get(resultType(), static_cast<uint64_t>(instruction.integerValue));
            break;
        case Opcode::floatingConstant:
            result = llvm::ConstantFP::get(resultType(), instruction.text); break;
        case Opcode::stringConstant: result = stringLiteral(instruction.text); break;
        case Opcode::stackAllocate:
            result = stack(resultType(), "v" + std::to_string(instruction.result->id)); break;
        case Opcode::zeroInitialize: {
            const auto id = values.at(instruction.operands[0]).type;
            if (!unit(id)) builder.CreateStore(llvm::Constant::getNullValue(llvmType(id)), argument(0));
            break;
        }
        case Opcode::load:
            result = unit(instruction.result->type) ? static_cast<llvm::Value*>(llvm::Constant::getNullValue(resultType()))
                    : builder.CreateLoad(resultType(), argument(0)); break;
        case Opcode::store:
            if (!unit(values.at(instruction.operands[0]).type)) builder.CreateStore(argument(0), argument(1));
            break;
        case Opcode::copyValue: {
            const auto id = instruction.result->type;
            result = argument(0);
            if (destruction->requiresDestruction(id)) {
                auto* destination = stack(resultType());
                copy(id, destination, spill(result));
                result = builder.CreateLoad(resultType(), destination);
            }
            break;
        }
        case Opcode::take:
            result = llvm::Constant::getNullValue(resultType());
            if (!unit(instruction.result->type)) {
                result = builder.CreateLoad(resultType(), argument(0));
                builder.CreateStore(llvm::Constant::getNullValue(resultType()), argument(0));
            }
            break;
        case Opcode::destroy:
            implicitCallLocation(builder.CreateCall(destroys.at(values.at(instruction.operands[0]).type),
                                                    {argument(0)})); break;
        case Opcode::add:
        case Opcode::subtract:
        case Opcode::multiply:
        case Opcode::divide:
        case Opcode::remainder: result = arithmetic(instruction); break;
        case Opcode::compare:
            result = comparison(ir::comparePredicate(instruction), argument(0), argument(1),
                    type(values.at(instruction.operands[0]).type).kind);
            break;
        case Opcode::bitAnd: result = builder.CreateAnd(argument(0), argument(1)); break;
        case Opcode::bitOr: result = builder.CreateOr(argument(0), argument(1)); break;
        case Opcode::bitXor: result = builder.CreateXor(argument(0), argument(1)); break;
        case Opcode::shiftLeft:
        case Opcode::shiftRight: result = shift(instruction); break;
        case Opcode::convert: result = convert(instruction); break;
        case Opcode::integerFits: {
            const auto sourceKind = type(values.at(instruction.operands[0]).type).kind;
            const auto targetId = static_cast<ir::TypeId>(instruction.integerValue);
            if (typing::isFloating(sourceKind)) {
                result = floatInRange(argument(0), sourceKind, type(targetId).kind);
            } else {
                llvm::Value* converted = nullptr;
                auto* outOfRange = conversionOutOfRange(argument(0), sourceKind, targetId, converted);
                result = builder.CreateNot(outOfRange, temporary());
            }
            break;
        }
        case Opcode::call: result = emitCall(instruction); break;
        case Opcode::functionAddress:
            result = functions.at(*instruction.callee);
            break;
        case Opcode::typeSize:
        case Opcode::typeAlignment: {
            // A `Void` slot is empty: it has no storage and needs no alignment (spec 20.12.5). The
            // portable module has no target layout yet, so the answer is the classic constant
            // expression the target's data layout folds: the offset of the next element of an array,
            // and of a `T` that follows one byte.
            const auto id = static_cast<ir::TypeId>(instruction.integerValue);
            if (unit(id)) {
                result = llvm::ConstantInt::get(resultType(), instruction.opcode == Opcode::typeSize ? 0 : 1);
                break;
            }
            auto* slot = llvmType(id);
            auto* null = llvm::ConstantPointerNull::get(builder.getPtrTy());
            llvm::Constant* address = nullptr;
            if (instruction.opcode == Opcode::typeSize) {
                address = llvm::ConstantExpr::getGetElementPtr(slot, null, llvm::ArrayRef<llvm::Constant*> {
                        llvm::ConstantInt::get(builder.getInt32Ty(), 1) });
            } else {
                auto* padded = llvm::StructType::get(context(), { builder.getInt8Ty(), slot });
                address = llvm::ConstantExpr::getGetElementPtr(padded, null, llvm::ArrayRef<llvm::Constant*> {
                        llvm::ConstantInt::get(builder.getInt32Ty(), 0), llvm::ConstantInt::get(builder.getInt32Ty(), 1) });
            }
            result = llvm::ConstantExpr::getPtrToInt(address, resultType());
            break;
        }
        case Opcode::integerAddress:
            result = builder.CreateIntToPtr(argument(0), pointer());
            break;
        case Opcode::destroyRange: {
            // Destroys `count` live elements of the type, last to first (decision 0025). A type that
            // needs no destruction has nothing to do.
            const auto id = static_cast<ir::TypeId>(instruction.integerValue);
            if (unit(id) || !destruction->requiresDestruction(id)) break;
            auto* base = builder.CreateIntToPtr(argument(0), pointer());
            auto* count = argument(1);
            auto* entryBlock = builder.GetInsertBlock();
            auto* header = llvm::BasicBlock::Create(context(), "range.header." + temporary(), activeFunction);
            auto* body = llvm::BasicBlock::Create(context(), "range.body." + temporary(), activeFunction);
            auto* exit = llvm::BasicBlock::Create(context(), "range.exit." + temporary(), activeFunction);
            builder.CreateBr(header);
            builder.SetInsertPoint(header);
            // Last to first, like every other destruction (spec 4.7); a count of 0 or less does nothing.
            auto* index = builder.CreatePHI(builder.getInt64Ty(), 2, "remaining");
            index->addIncoming(count, entryBlock);
            builder.CreateCondBr(builder.CreateICmpSGT(index, builder.getInt64(0)), body, exit);
            builder.SetInsertPoint(body);
            auto* previous = builder.CreateSub(index, builder.getInt64(1), "previous");
            builder.CreateCall(destroys.at(id), { builder.CreateGEP(llvmType(id), base, { previous }) });
            index->addIncoming(previous, body);
            builder.CreateBr(header);
            builder.SetInsertPoint(exit);
            break;
        }
        case Opcode::stackBlock: {
            // Contiguous storage for a constant number of slots, allocated in the prologue (once per invocation).
            const auto id = static_cast<ir::TypeId>(instruction.integerValue);
            const auto* count = llvm::dyn_cast<llvm::ConstantInt>(argument(0));
            if (count == nullptr) throw std::runtime_error("stack_block needs a constant count");
            if (unit(id) || count->isZero()) {
                result = builder.getInt64(0);
                break;
            }
            auto* block = stack(llvm::ArrayType::get(llvmType(id), count->getZExtValue()));
            result = builder.CreatePtrToInt(block, builder.getInt64Ty());
            break;
        }
        case Opcode::slotAddress: {
            // Element `index` of a run of `T` slots: `base + index * size`, unchecked; the library checks the
            // bounds. A plain (not `inbounds`) GEP, so an address that is never loaded through, or a zero-size
            // element at base 0, is an ordinary value and not poison (decision 0026).
            const auto id = static_cast<ir::TypeId>(instruction.integerValue);
            if (unit(id)) {
                result = argument(0);
                break;
            }
            auto* base = builder.CreateIntToPtr(argument(0), pointer());
            result = builder.CreatePtrToInt(
                    builder.CreateGEP(llvmType(id), base, { argument(1) }), builder.getInt64Ty());
            break;
        }
        case Opcode::cloneAt: {
            const auto id = static_cast<ir::TypeId>(instruction.integerValue);
            copy(id, builder.CreateIntToPtr(argument(0), pointer()), builder.CreateIntToPtr(argument(1), pointer()));
            break;
        }
        case Opcode::typeHelper: {
            const auto id = static_cast<ir::TypeId>(instruction.integerValue);
            result = builder.CreatePtrToInt(helper(id, ir::typeHelperKind(instruction) == ir::TypeHelperKind::clone),
                                            builder.getInt64Ty());
            break;
        }
        case Opcode::trapIf: trap(argument(0), instruction.text); break;
        case Opcode::pointerToInteger:
            result = builder.CreatePtrToInt(argument(0), builder.getInt64Ty());
            break;
        case Opcode::callIndirect: {
            // One indirect call with the type's signature: definitions are declared from the same
            // helper, so caller and callee agree on convention and attributes (decision 0020).
            std::vector<llvm::Value*> arguments;
            for (size_t index = 1; index < instruction.operands.size(); ++index) {
                arguments.push_back(argument(index));
            }
            const auto functionType = values.at(instruction.operands[0]).type;
            auto* call = builder.CreateCall(signatureType(functionType), argument(0), arguments);
            call->setAttributes(signatureAttributes(functionType));
            result = call;
            break;
        }
        case Opcode::constructStruct:
            result = llvm::PoisonValue::get(resultType());
            if (instruction.operands.empty()) result = llvm::Constant::getNullValue(resultType());
            for (size_t index = 0; index < instruction.operands.size(); ++index) {
                result = builder.CreateInsertValue(result, argument(index), static_cast<unsigned>(index), temporary());
            }
            break;
        case Opcode::fieldAddress:
        case Opcode::extractField: {
            const auto id = values.at(instruction.operands[0]).type;
            const auto& fields = structures.at(id)->fields;
            const auto found = std::find_if(fields.begin(), fields.end(), [&instruction](const auto& field) {
                return field.symbol == instruction.symbol;
            });
            if (found == fields.end()) return false;
            const auto index = static_cast<unsigned>(std::distance(fields.begin(), found));
            result = instruction.opcode == Opcode::fieldAddress ? field(llvmType(id), argument(0), index)
                    : builder.CreateExtractValue(argument(0), index);
            break;
        }
        case Opcode::constructEnum: {
            const auto id = instruction.result->type;
            const auto& cases = enumerations.at(id)->cases;
            const auto found = std::find_if(cases.begin(), cases.end(), [&instruction](const auto& definition) {
                return definition.symbol == instruction.symbol;
            });
            if (found == cases.end()) return false;
            std::vector<llvm::Value*> payloads;
            for (const auto id : instruction.operands) payloads.push_back(operand(id));
            result = constructEnum(id, static_cast<size_t>(std::distance(cases.begin(), found)), payloads);
            break;
        }
        case Opcode::extractPayload:
            result = extractPayload(values.at(instruction.operands[0]).type, argument(0),
                    *instruction.symbol, static_cast<size_t>(instruction.integerValue)); break;
        case Opcode::payloadAddress: {
            const auto id = values.at(instruction.operands[0]).type;
            const auto& cases = enumerations.at(id)->cases;
            const auto found = std::find_if(cases.begin(), cases.end(), [&instruction](const auto& definition) {
                return definition.symbol == *instruction.symbol;
            });
            if (found == cases.end()) return false;
            result = payload(llvmType(id), argument(0),
                    payloadOffsets(*found).at(static_cast<size_t>(instruction.integerValue)));
            break;
        }
        case Opcode::branch: builder.CreateBr(blocks.at(instruction.targets[0])); break;
        case Opcode::conditionalBranch:
            builder.CreateCondBr(argument(0), blocks.at(instruction.targets[0]), blocks.at(instruction.targets[1])); break;
        case Opcode::switchPattern: {
            for (const auto& arm : instruction.switchCases) {
                if (arm.pattern.kind == ir::PatternKind::wildcard) {
                    builder.CreateBr(blocks.at(arm.target));
                    return true;
                }
                auto* condition = pattern(arm.pattern, argument(0));
                auto* next = llvm::BasicBlock::Create(context(), "pattern." + temporary(), activeFunction);
                builder.CreateCondBr(condition, blocks.at(arm.target), next);
                builder.SetInsertPoint(next);
            }
            builder.CreateUnreachable();
            break;
        }
        case Opcode::ret:
            if (instruction.operands.empty()) builder.CreateRetVoid();
            else builder.CreateRet(argument(0));
            break;
        case Opcode::unreachable: builder.CreateUnreachable(); break;
        default:
            if (!emitCollection(instruction, result)) return false;
            break;
    }
    if (instruction.result.has_value()) {
        if (result == nullptr || result->getType()->isVoidTy()) return false;
        if (llvm::isa<llvm::Instruction>(result) && !result->hasName()) {
            result->setName("v" + std::to_string(instruction.result->id));
        }
        operands[instruction.result->id] = result;
    }
    return true;
}

void Builder::trap(llvm::Value* condition, std::string_view message) {
    auto* failure = llvm::BasicBlock::Create(context(), "trap." + temporary(), activeFunction);
    auto* continuation = llvm::BasicBlock::Create(context(), "checked." + temporary(), activeFunction);
    builder.CreateCondBr(condition, failure, continuation);
    builder.SetInsertPoint(failure);
    // The runtime's panic is written in Joyeer and takes the message as an
    // address-sized integer; the C ABI is the same as for a `const char*`.
    auto* panic = call("joyeer_panic", builder.getVoidTy(), {
            builder.CreatePtrToInt(stringLiteral(message, true), builder.getInt64Ty())});
    if (auto* function = panic->getCalledFunction()) {
        function->addFnAttr(llvm::Attribute::Cold);
        function->addFnAttr(llvm::Attribute::NoReturn);
    }
    builder.CreateUnreachable();
    builder.SetInsertPoint(continuation);
}

llvm::Value* Builder::arithmetic(const ir::Instruction& instruction) {
    auto* left = operand(instruction.operands[0]);
    auto* right = operand(instruction.operands[1]);
    const auto kind = type(values.at(instruction.operands[0]).type).kind;
    if (typing::isFloating(kind)) {
        switch (instruction.opcode) {
            case ir::Opcode::add: return builder.CreateFAdd(left, right);
            case ir::Opcode::subtract: return builder.CreateFSub(left, right);
            case ir::Opcode::multiply: return builder.CreateFMul(left, right);
            case ir::Opcode::divide: return builder.CreateFDiv(left, right);
            default: return nullptr;
        }
    }
    if (!typing::isInteger(kind)) {
        report(DiagnosticId::unsupportedInstruction, instruction.span, "unsupported arithmetic operand type");
        return nullptr;
    }
    const auto bits = typing::scalarBitWidth(kind);
    const bool signedValue = typing::isSignedInteger(kind);
    if (instruction.opcode == ir::Opcode::divide || instruction.opcode == ir::Opcode::remainder) {
        const bool divide = instruction.opcode == ir::Opcode::divide;
        const auto operation = std::string(divide ? "division" : "remainder");
        trap(builder.CreateICmpEQ(right, integer(0, bits), temporary()), "integer " + operation + " by zero");
        if (!signedValue) return divide ? builder.CreateUDiv(left, right) : builder.CreateURem(left, right);
        auto* minimum = builder.CreateICmpEQ(left, integer(uint64_t{1} << (bits - 1), bits), temporary());
        auto* negativeOne = builder.CreateICmpEQ(right, integer(UINT64_MAX, bits), temporary());
        trap(builder.CreateAnd(minimum, negativeOne, temporary()), "integer " + operation + " overflow");
        return divide ? builder.CreateSDiv(left, right) : builder.CreateSRem(left, right);
    }
    if (!signedValue) {
        switch (instruction.opcode) {
            case ir::Opcode::add: return builder.CreateAdd(left, right);
            case ir::Opcode::subtract: return builder.CreateSub(left, right);
            case ir::Opcode::multiply: return builder.CreateMul(left, right);
            default: return nullptr;
        }
    }
    llvm::Intrinsic::ID intrinsic = llvm::Intrinsic::not_intrinsic;
    std::string message;
    switch (instruction.opcode) {
        case ir::Opcode::add: intrinsic = llvm::Intrinsic::sadd_with_overflow; message = "addition"; break;
        case ir::Opcode::subtract: intrinsic = llvm::Intrinsic::ssub_with_overflow; message = "subtraction"; break;
        case ir::Opcode::multiply: intrinsic = llvm::Intrinsic::smul_with_overflow; message = "multiplication"; break;
        default: return nullptr;
    }
    auto* checked = builder.CreateCall(llvm::Intrinsic::getOrInsertDeclaration(&module(), intrinsic, {left->getType()}),
            {left, right}, temporary());
    trap(builder.CreateExtractValue(checked, 1, temporary()), "integer " + message + " overflow");
    return builder.CreateExtractValue(checked, 0);
}

// Converts `value` to the target integer type by keeping the low bits (widening by the
// source signedness) and returns whether the exact value is not representable there.
llvm::Value* Builder::conversionOutOfRange(llvm::Value* value, typing::TypeKind sourceKind,
        ir::TypeId targetId, llvm::Value*& converted) {
    const auto targetKind = type(targetId).kind;
    const bool sourceSigned = typing::isSignedInteger(sourceKind);
    const bool targetSigned = typing::isSignedInteger(targetKind);
    auto* targetType = llvmType(targetId);
    const auto resize = [this](llvm::Value* input, llvm::Type* to, bool signedSource) -> llvm::Value* {
        return signedSource ? builder.CreateSExtOrTrunc(input, to, temporary())
                            : builder.CreateZExtOrTrunc(input, to, temporary());
    };
    converted = resize(value, targetType, sourceSigned);

    // The value is representable when converting back reproduces it and the
    // sign did not flip.
    auto* roundTrip = resize(converted, value->getType(), targetSigned);
    llvm::Value* outOfRange = builder.CreateICmpNE(roundTrip, value, temporary());
    if (sourceSigned && !targetSigned) {
        outOfRange = builder.CreateOr(outOfRange, builder.CreateICmpSLT(
                value, llvm::ConstantInt::get(value->getType(), 0), temporary()), temporary());
    } else if (!sourceSigned && targetSigned) {
        outOfRange = builder.CreateOr(outOfRange, builder.CreateICmpSLT(
                converted, llvm::ConstantInt::get(targetType, 0), temporary()), temporary());
    }
    return outOfRange;
}

// Ordered IEEE 754 range test matching decision 0041 (NaN and +/-Inf yield false).
llvm::Value* Builder::floatInRange(llvm::Value* value, typing::TypeKind sourceKind,
        typing::TypeKind targetKind) {
    const auto targetWidth = typing::scalarBitWidth(targetKind);
    const bool targetSigned = typing::isSignedInteger(targetKind);
    const unsigned precision = sourceKind == typing::TypeKind::float32 ? 24u : 53u;
    auto* fpType = value->getType();
    const double upper = std::ldexp(1.0, targetSigned ? static_cast<int>(targetWidth - 1)
                                                      : static_cast<int>(targetWidth));
    llvm::Value* inLower = nullptr;
    if (!targetSigned) {
        inLower = builder.CreateFCmpOGT(value, llvm::ConstantFP::get(fpType, -1.0), temporary());
    } else if (targetWidth - 1 < precision) {
        inLower = builder.CreateFCmpOGT(value, llvm::ConstantFP::get(fpType, -upper - 1.0), temporary());
    } else {
        inLower = builder.CreateFCmpOGE(value, llvm::ConstantFP::get(fpType, -upper), temporary());
    }
    auto* inUpper = builder.CreateFCmpOLT(value, llvm::ConstantFP::get(fpType, upper), temporary());
    return builder.CreateAnd(inLower, inUpper, temporary());
}

llvm::Value* Builder::convert(const ir::Instruction& instruction) {
    auto* value = operand(instruction.operands[0]);
    const auto sourceKind = type(values.at(instruction.operands[0]).type).kind;
    const auto targetId = instruction.result->type;
    const auto targetKind = type(targetId).kind;
    auto* targetType = llvmType(targetId);

    if (typing::isInteger(sourceKind) && typing::isFloating(targetKind)) {
        return typing::isSignedInteger(sourceKind)
                ? builder.CreateSIToFP(value, targetType, temporary())
                : builder.CreateUIToFP(value, targetType, temporary());
    }
    if (typing::isFloating(sourceKind) && typing::isFloating(targetKind)) {
        if (sourceKind == targetKind) return value;
        return sourceKind == typing::TypeKind::float32
                ? builder.CreateFPExt(value, targetType, temporary())
                : builder.CreateFPTrunc(value, targetType, temporary());
    }
    if (typing::isFloating(sourceKind) && typing::isInteger(targetKind)) {
        // Guard before fptosi/fptoui so NaN, infinity, and out-of-range values never produce LLVM poison.
        trap(builder.CreateNot(floatInRange(value, sourceKind, targetKind), temporary()),
                "float conversion out of range");
        return typing::isSignedInteger(targetKind)
                ? builder.CreateFPToSI(value, targetType, temporary())
                : builder.CreateFPToUI(value, targetType, temporary());
    }

    llvm::Value* converted = nullptr;
    auto* outOfRange = conversionOutOfRange(value, sourceKind, targetId, converted);
    if (ir::conversionMode(instruction) == ir::ConversionMode::wrapping) return converted;
    trap(outOfRange, "integer conversion out of range");
    return converted;
}

llvm::Value* Builder::shift(const ir::Instruction& instruction) {
    auto* value = operand(instruction.operands[0]);
    auto* count = operand(instruction.operands[1]);
    const auto kind = type(values.at(instruction.operands[0]).type).kind;
    const auto bits = typing::scalarBitWidth(kind);
    // A negative signed count wraps to a large unsigned value, so one unsigned
    // comparison rejects both negative counts and counts at or past the width.
    auto* width = llvm::ConstantInt::get(count->getType(), bits);
    trap(builder.CreateICmpUGE(count, width, temporary()), "integer shift count out of range");
    auto* amount = builder.CreateZExtOrTrunc(count, value->getType(), temporary());
    if (instruction.opcode == ir::Opcode::shiftLeft) return builder.CreateShl(value, amount);
    return typing::isSignedInteger(kind) ? builder.CreateAShr(value, amount)
                                         : builder.CreateLShr(value, amount);
}

// Literal String patterns keep this call in the backend; String operators are prelude calls (decision 0028 stage 3).
// The data pointers pass as integers, the collections prelude's declaration of the same symbol.
llvm::Value* Builder::stringsEqual(llvm::Value* left, llvm::Value* right) {
    const auto data = [&](llvm::Value* string) {
        return builder.CreatePtrToInt(builder.CreateExtractValue(string, 0, temporary()), builder.getInt64Ty(),
                                      temporary());
    };
    return call("joyeer_string_equal_abi", builder.getInt1Ty(), {data(left),
            builder.CreateExtractValue(left, 1, temporary()), data(right),
            builder.CreateExtractValue(right, 1, temporary())});
}

// Scalar operands only: the verifier rejects any other `compare`.
llvm::Value* Builder::comparison(ir::ComparePredicate compared, llvm::Value* left, llvm::Value* right,
        typing::TypeKind kind) {
    using Predicate = ir::ComparePredicate;
    if (left->getType()->isFloatingPointTy()) {
        // Ordered, except `!=`, which is true for NaN (decision 0028).
        llvm::CmpInst::Predicate predicate = llvm::CmpInst::FCMP_OEQ;
        switch (compared) {
            case Predicate::less: predicate = llvm::CmpInst::FCMP_OLT; break;
            case Predicate::lessEqual: predicate = llvm::CmpInst::FCMP_OLE; break;
            case Predicate::greater: predicate = llvm::CmpInst::FCMP_OGT; break;
            case Predicate::greaterEqual: predicate = llvm::CmpInst::FCMP_OGE; break;
            case Predicate::equal: predicate = llvm::CmpInst::FCMP_OEQ; break;
            case Predicate::notEqual: predicate = llvm::CmpInst::FCMP_UNE; break;
        }
        return builder.CreateFCmp(predicate, left, right);
    }
    const bool signedValue = typing::isSignedInteger(kind);
    llvm::CmpInst::Predicate predicate = llvm::CmpInst::ICMP_EQ;
    switch (compared) {
        case Predicate::less: predicate = signedValue ? llvm::CmpInst::ICMP_SLT : llvm::CmpInst::ICMP_ULT; break;
        case Predicate::lessEqual: predicate = signedValue ? llvm::CmpInst::ICMP_SLE : llvm::CmpInst::ICMP_ULE; break;
        case Predicate::greater: predicate = signedValue ? llvm::CmpInst::ICMP_SGT : llvm::CmpInst::ICMP_UGT; break;
        case Predicate::greaterEqual: predicate = signedValue ? llvm::CmpInst::ICMP_SGE : llvm::CmpInst::ICMP_UGE; break;
        case Predicate::equal: predicate = llvm::CmpInst::ICMP_EQ; break;
        case Predicate::notEqual: predicate = llvm::CmpInst::ICMP_NE; break;
    }
    return builder.CreateICmp(predicate, left, right);
}

llvm::Value* Builder::constructEnum(ir::TypeId id, size_t tag, llvm::ArrayRef<llvm::Value*> payloads) {
    auto* address = stack(llvmType(id));
    builder.CreateStore(llvm::Constant::getNullValue(llvmType(id)), address);
    builder.CreateStore(integer(tag, 32), field(llvmType(id), address, 0));
    const auto& definition = enumerations.at(id)->cases.at(tag);
    const auto offsets = payloadOffsets(definition);
    for (size_t index = 0; index < payloads.size(); ++index) {
        if (!unit(definition.payloadTypes.at(index))) {
            builder.CreateStore(payloads[index], payload(llvmType(id), address, offsets.at(index)));
        }
    }
    return builder.CreateLoad(llvmType(id), address);
}

llvm::Value* Builder::extractPayload(ir::TypeId id, llvm::Value* value,
        semantic::SymbolId symbol, size_t index) {
    const auto& cases = enumerations.at(id)->cases;
    const auto found = std::find_if(cases.begin(), cases.end(), [symbol](const auto& definition) {
        return definition.symbol == symbol;
    });
    if (found == cases.end()) throw std::runtime_error("invalid enum payload case");
    const auto payloadType = found->payloadTypes.at(index);
    if (unit(payloadType)) return llvm::Constant::getNullValue(llvmType(payloadType));
    return builder.CreateLoad(llvmType(payloadType),
            payload(llvmType(id), spill(value), payloadOffsets(*found).at(index)), temporary());
}

llvm::Value* Builder::pattern(const ir::Pattern& tested, llvm::Value* value) {
    if (tested.kind == ir::PatternKind::wildcard) return integer(1, 1);
    if (tested.kind == ir::PatternKind::stringLiteral) {
        return stringsEqual(value, stringLiteral(tested.text));
    }
    if (tested.kind == ir::PatternKind::floatingLiteral) {
        return builder.CreateFCmpOEQ(value, llvm::ConstantFP::get(value->getType(), tested.text));
    }
    if (tested.kind != ir::PatternKind::enumCase) {
        return builder.CreateICmpEQ(value, llvm::ConstantInt::get(value->getType(),
                static_cast<uint64_t>(tested.integerValue)), temporary());
    }
    const auto& cases = enumerations.at(tested.type)->cases;
    const auto found = std::find_if(cases.begin(), cases.end(), [&tested](const auto& definition) {
        return definition.symbol == tested.symbol;
    });
    if (found == cases.end()) throw std::runtime_error("invalid enum pattern case");
    auto* tagMatches = builder.CreateICmpEQ(builder.CreateExtractValue(value, 0, temporary()),
            integer(static_cast<uint64_t>(std::distance(cases.begin(), found)), 32), temporary());
    std::vector<size_t> indices;
    for (size_t index = 0; index < tested.payloads.size(); ++index) {
        if (tested.payloads[index].kind != ir::PatternKind::wildcard) indices.push_back(index);
    }
    if (indices.empty()) return tagMatches;

    // Short-circuit before touching payloads: inactive storage is not a value.
    // The PHI joins only boolean matches; Joyeer values remain explicit SSA.
    auto* done = llvm::BasicBlock::Create(context(), "pattern.done." + temporary(), activeFunction);
    auto* testPayload = llvm::BasicBlock::Create(context(), "pattern.payload." + temporary(), activeFunction);
    auto* tagBlock = builder.GetInsertBlock();
    builder.CreateCondBr(tagMatches, testPayload, done);
    std::vector<llvm::BasicBlock*> failed {tagBlock};
    builder.SetInsertPoint(testPayload);
    llvm::Value* matches = nullptr;
    for (size_t ordinal = 0; ordinal < indices.size(); ++ordinal) {
        const auto index = indices[ordinal];
        matches = pattern(tested.payloads[index], extractPayload(tested.type, value, *tested.symbol, index));
        if (ordinal + 1 < indices.size()) {
            auto* next = llvm::BasicBlock::Create(context(), "pattern.payload." + temporary(), activeFunction);
            failed.push_back(builder.GetInsertBlock());
            builder.CreateCondBr(matches, next, done);
            builder.SetInsertPoint(next);
        }
    }
    auto* finalBlock = builder.GetInsertBlock();
    builder.CreateBr(done);
    builder.SetInsertPoint(done);
    auto* phi = builder.CreatePHI(builder.getInt1Ty(), static_cast<unsigned>(failed.size() + 1), temporary());
    for (auto* block : failed) phi->addIncoming(integer(0, 1), block);
    phi->addIncoming(matches, finalBlock);
    return phi;
}

void Builder::emitEntry() {
    const ir::Function* entry = nullptr;
    for (const auto& function : source.functions) {
        if (function.isExternal || !function.isRootModule || function.name != "main") continue;
        if (entry != nullptr) {
            diagnostics.push_back({DiagnosticId::invalidEntryPoint,
                    function.debugLocation.has_value() ? function.debugLocation->span : SourceSpan{},
                    function.id, std::nullopt, "root module contains multiple 'main' entry functions"});
            return;
        }
        entry = &function;
    }
    if (entry == nullptr) return;
    const bool legacy = entry->parameters.empty() && unit(entry->resultType);
    bool arguments = false;
    if (entry->parameters.size() == 1 && type(entry->resultType).kind == typing::TypeKind::integer) {
        const auto& parameter = entry->parameters.front();
        const auto& parameterType = type(parameter.value.type);
        arguments = parameter.label == "args" && !parameter.isMutable && !parameter.isConsuming &&
                parameter.value.category == ir::ValueCategory::value &&
                isArrayRole(parameter.value.type) && parameterType.arguments.size() == 1 &&
                type(parameterType.arguments[0]).kind == typing::TypeKind::string;
    }
    if (!legacy && !arguments) {
        diagnostics.push_back({DiagnosticId::invalidEntryPoint,
                entry->debugLocation.has_value() ? entry->debugLocation->span : SourceSpan{}, entry->id,
                std::nullopt, "entry function must have signature 'func main()' or 'func main(args: [String]): Int'"});
        return;
    }
    for (const auto* symbol : {"joyeer_main", "joyeer_main_uses_arguments"}) {
        if (module().getNamedValue(symbol) != nullptr) {
            diagnostics.push_back({DiagnosticId::invalidEntryPoint,
                    entry->debugLocation.has_value() ? entry->debugLocation->span : SourceSpan{},
                    entry->id, std::nullopt,
                    "native binding conflicts with toolchain entry symbol '" + std::string(symbol) + "'"});
            return;
        }
    }
    // The native C runtime calls these stable adapters, not the source main's
    // language-specific signature. Ownership of argv remains with the runtime.
    auto* usesArguments = llvm::Function::Create(llvm::FunctionType::get(builder.getInt32Ty(), false),
            llvm::GlobalValue::ExternalLinkage, "joyeer_main_uses_arguments", module());
    builder.SetInsertPoint(llvm::BasicBlock::Create(context(), "entry", usesArguments));
    builder.CreateRet(integer(arguments ? 1 : 0, 32));
    auto* wrapper = llvm::Function::Create(llvm::FunctionType::get(builder.getInt64Ty(), {pointer()}, false),
            llvm::GlobalValue::ExternalLinkage, "joyeer_main", module());
    wrapper->getArg(0)->setName("args");
    auto* target = functions.at(entry->id);
    if (target->hasInternalLinkage()) {
        // Internalized `main` (e.g. `--emit-object`) can be inlined into `joyeer_main` at -O1+;
        // an artificial subprogram preserves all inlined DWARF locations and variable records.
        artificialWrapperDebug(wrapper, entry->debugLocation.has_value() ? entry->debugLocation->span.sourceId : 0u);
    } else {
        builder.SetCurrentDebugLocation(nullptr);
    }
    builder.SetInsertPoint(llvm::BasicBlock::Create(context(), "entry", wrapper));
    if (arguments) {
        auto* value = builder.CreateLoad(llvmType(entry->parameters[0].value.type), wrapper->getArg(0), "arguments");
        builder.CreateRet(builder.CreateCall(target, {value}, "status"));
    } else {
        builder.CreateCall(target);
        builder.CreateRet(integer(0));
    }
    subprogram = nullptr;
    builder.SetCurrentDebugLocation(nullptr);
    hasEntryPoint = true;
}

} // namespace joyeer::llvmbackend::native