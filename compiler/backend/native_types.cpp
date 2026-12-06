#include "native_ir.h"
#include "compiler/frontend/intrinsics.h"

#include "llvm/IR/Constants.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/Verifier.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"

#include <algorithm>
#include <stdexcept>

namespace joyeer::llvmbackend::native {

namespace {
size_t alignTo(size_t size, size_t alignment) {
    return (size + alignment - 1) / alignment * alignment;
}

llvm::Attribute::AttrKind cExtension(const llvm::Triple& target, llvm::Type* type, bool isSigned) {
    if (!type->isIntegerTy() || type->getIntegerBitWidth() >= 32) return llvm::Attribute::None;
    const bool extended = target.isOSDarwin() ||
            (target.getArch() == llvm::Triple::x86_64 &&
             (!target.isOSWindows() || type->isIntegerTy(1)));
    return !extended ? llvm::Attribute::None :
            isSigned ? llvm::Attribute::SExt : llvm::Attribute::ZExt;
}
}

Builder::Builder(ModuleStorage& storage, const ir::Module& source, EmitOptions options)
    : storage(storage),
      source(source),
      options(std::move(options)),
      targetTriple(this->options.targetTriple.empty()
              ? llvm::sys::getDefaultTargetTriple()
              : llvm::Triple::normalize(this->options.targetTriple)),
      builder(storage.context) {
    storage.module = std::make_unique<llvm::Module>(source.sourceName, context());
    module().setSourceFileName(source.sourceName);
    for (const auto& value : source.types) types.emplace(value.id, &value);
    for (const auto& value : source.structures) structures.emplace(value.type, &value);
    for (const auto& value : source.enumerations) enumerations.emplace(value.type, &value);
    for (const auto& value : source.functions) sourceFunctions.emplace(value.id, &value);
    for (const auto& value : source.debugScopes) sourceDebugScopes.emplace(value.id, &value);
    for (const auto& value : source.debugVariables) sourceDebugVariables.emplace(value.id, &value);
}

void Builder::report(DiagnosticId id, SourceSpan span, std::string message) {
    diagnostics.push_back({id, span,
            currentFunction == nullptr ? std::nullopt : std::optional(currentFunction->id),
            currentBlock == nullptr ? std::nullopt : std::optional(currentBlock->id),
            std::move(message)});
}

std::vector<Diagnostic> Builder::build() {
    const auto verification = ir::Verifier().verify(source);
    if (!verification.succeeded()) {
        for (const auto& error : verification.errors) {
            diagnostics.push_back({DiagnosticId::invalidModule, {}, error.function,
                    error.block, std::string(ir::verificationErrorName(error.id)) + ": " + error.message});
        }
        return std::move(diagnostics);
    }
    try {
        const llvm::Triple& target = targetTriple;
        const bool supportedLinux = target.getOS() == llvm::Triple::Linux &&
                (target.getEnvironment() == llvm::Triple::GNU || target.getEnvironment() == llvm::Triple::Musl);
        const bool supportedMacOS = target.getOS() == llvm::Triple::MacOSX &&
                target.getEnvironment() == llvm::Triple::UnknownEnvironment;
        const bool supportedHostDarwin = options.targetTriple.empty() && target.getOS() == llvm::Triple::Darwin &&
                target.getEnvironment() == llvm::Triple::UnknownEnvironment;
        const bool supportedIOS = target.getOS() == llvm::Triple::IOS &&
                (target.getEnvironment() == llvm::Triple::UnknownEnvironment || target.isSimulatorEnvironment()) &&
                target.getArch() == llvm::Triple::aarch64 &&
                target.getOSMajorVersion() >= 16;
        const bool supportedTarget =
                (target.getArch() == llvm::Triple::x86_64 || target.getArch() == llvm::Triple::aarch64) &&
                (supportedLinux || supportedMacOS || supportedHostDarwin || target.isWindowsMSVCEnvironment() ||
                 supportedIOS);
        if (!options.targetTriple.empty() && !supportedTarget) {
            report(DiagnosticId::unsupportedType, {},
                    "target triple '" + options.targetTriple + "' is not supported");
            return std::move(diagnostics);
        }
        for (const auto& function : source.functions) {
            if (function.nativeBinding.has_value() && !supportedTarget) {
                report(DiagnosticId::unsupportedType, function.nativeBinding->span,
                        "C scalar ABI is not supported for target '" + target.str() + "'");
                return std::move(diagnostics);
            }
        }
        destruction.emplace(source);
        defineTypes();
        if (options.emitLineTables) {
            if (source.sourceFile(0) == nullptr) {
                report(DiagnosticId::invalidModule, {},
                        "LLVM line-table emission requires module source info");
                return std::move(diagnostics);
            }
            initializeDebug();
        }
        // Reserve C linkage names first, so private generated helpers can never
        // take a native symbol and force LLVM to rename the public entry.
        for (const auto& function : source.functions) {
            if (!function.nativeBinding.has_value()) continue;
            const auto& binding = *function.nativeBinding;
            if (binding.dataSymbol) {
                declareDataSymbol(binding.symbol);
            } else if (const auto* descriptor = intrinsic::find(binding.symbol); descriptor != nullptr) {
                if (descriptor->operation == intrinsic::Operation::darwinFcntlInt) declareDarwinFcntl();
                if (descriptor->operation == intrinsic::Operation::darwinOpenAtMode) declareDarwinOpenAt();
            } else if (!intrinsic::reserved(binding.symbol)) {
                declareNativeFunction(function);
            }
        }
        emitOwnership();
        // Declare source functions before emitting their bodies so recursive
        // and forward calls do not depend on source declaration order.
        for (const auto& function : source.functions) {
            if (!function.isExternal) {
                functions.emplace(function.id, declareFunction(function));
            } else if (function.nativeBinding.has_value() && !function.nativeBinding->dataSymbol &&
                       !intrinsic::reserved(function.nativeBinding->symbol)) {
                functions.emplace(function.id, declareNativeFunction(function));
            }
        }
        emitOwnershipBodies();
        for (const auto& function : source.functions) {
            if (!function.isExternal) emitFunction(function);
            if (!diagnostics.empty()) break;
        }
        if (diagnostics.empty()) {
            for (const auto& function : source.functions) {
                if (function.nativeBinding.has_value() &&
                    function.nativeBinding->kind == NativeBindingKind::cExport) {
                    emitNativeExport(function);
                }
            }
            if (!source.isRuntimeObject) emitEntry();
        }
        // Every function defined here is `nounwind`: Joyeer functions through their signature attributes, and the
        // generated ownership helpers and entry adapters because they call only those and the runtime, where a panic
        // ends the process. Each keeps an asynchronous unwind table, which `nounwind` alone would drop, for debuggers,
        // profilers and crash dumps. Imported C functions keep their own attributes.
        // The module flag gives the same table to functions that later passes create, such as sanitizer constructors.
        module().setUwtable(llvm::UWTableKind::Async);
        for (auto& defined : module()) {
            if (defined.isDeclaration()) continue;
            defined.setDoesNotThrow();
            defined.setUWTableKind(llvm::UWTableKind::Async);
        }
        if (debug) {
            debug->finalize();
            // Preserve the existing textual debug-intrinsic contract while
            // constructing all metadata through DIBuilder's object API.
            module().convertFromNewDbgValues();
        }
        if (diagnostics.empty()) {
            std::string message;
            llvm::raw_string_ostream stream(message);
            if (llvm::verifyModule(module(), &stream)) {
                report(DiagnosticId::invalidModule, {}, "LLVM verification failed: " + message);
            }
        }
    } catch (const std::exception& error) {
        if (diagnostics.empty()) {
            report(DiagnosticId::unsupportedInstruction, {}, error.what());
        }
    }
    return std::move(diagnostics);
}

llvm::Type* Builder::llvmType(ir::TypeId id) {
    if (const auto found = loweredTypes.find(id); found != loweredTypes.end()) return found->second;
    const auto found = types.find(id);
    if (found == types.end()) {
        report(DiagnosticId::unsupportedType, {}, "unknown Joyeer IR type " + std::to_string(id));
        throw std::runtime_error("unknown Joyeer IR type");
    }
    llvm::Type* result = nullptr;
    std::string name;
    if (typing::isInteger(found->second->kind)) {
        result = builder.getIntNTy(typing::scalarBitWidth(found->second->kind));
    } else if (found->second->kind == typing::TypeKind::float32) {
        result = builder.getFloatTy();
    } else if (found->second->kind == typing::TypeKind::float64) {
        result = builder.getDoubleTy();
    }
    switch (found->second->kind) {
        case typing::TypeKind::voidType: result = llvm::StructType::get(context()); break;
        case typing::TypeKind::never: result = builder.getVoidTy(); break;
        case typing::TypeKind::boolean: result = builder.getInt1Ty(); break;
        case typing::TypeKind::function: result = pointer(); break;
        case typing::TypeKind::string: name = "joyeer.string"; break;
        case typing::TypeKind::structure:
        case typing::TypeKind::enumeration:
            break;
        default: break;
    }
    if (!name.empty()) {
        auto* aggregate = llvm::StructType::getTypeByName(context(), name);
        if (aggregate == nullptr) {
            aggregate = llvm::StructType::create(context(), name);
            std::vector<llvm::Type*> fields {pointer(), builder.getInt64Ty()};
            if (found->second->kind != typing::TypeKind::string) fields.push_back(builder.getInt64Ty());
            aggregate->setBody(fields);
        }
        result = aggregate;
    }
    if (result == nullptr) {
        report(DiagnosticId::unsupportedType, {}, "LLVM lowering is not implemented for type '" +
                found->second->name + "'");
        throw std::runtime_error("unsupported Joyeer IR type");
    }
    loweredTypes.emplace(id, result);
    return result;
}

Layout Builder::layout(ir::TypeId id) {
    if (const auto found = layouts.find(id); found != layouts.end()) return found->second;
    const auto& info = type(id);
    if (!layoutStack.insert(id).second) {
        report(DiagnosticId::unsupportedType, {}, "recursive inline layout for type '" + info.name + "'");
        throw std::runtime_error("recursive inline layout");
    }
    Layout result;
    if (typing::isNumeric(info.kind)) {
        const auto size = typing::scalarBitWidth(info.kind) / 8;
        result = {size, size};
    }
    switch (info.kind) {
        case typing::TypeKind::voidType:
        case typing::TypeKind::never: break;
        case typing::TypeKind::boolean:
        case typing::TypeKind::uint8: result = {1, 1}; break;
        case typing::TypeKind::integer:
        // A function value is a code address; its parameter types are not part of its layout.
        case typing::TypeKind::function: result = {8, 8}; break;
        case typing::TypeKind::string: result = {16, 8}; break;
        case typing::TypeKind::structure:
            for (const auto& field : structures.at(id)->fields) {
                const auto fieldLayout = layout(field.type);
                result.size = alignTo(result.size, fieldLayout.alignment) + fieldLayout.size;
                result.alignment = std::max(result.alignment, fieldLayout.alignment);
            }
            result.size = alignTo(result.size, result.alignment);
            break;
        case typing::TypeKind::enumeration: {
            size_t payloadSize = 0;
            for (const auto& enumCase : enumerations.at(id)->cases) {
                size_t size = 0;
                for (const auto payloadType : enumCase.payloadTypes) {
                    const auto valueLayout = layout(payloadType);
                    size = alignTo(size, valueLayout.alignment) + valueLayout.size;
                }
                payloadSize = std::max(payloadSize, alignTo(size, 8));
            }
            result = {8 + payloadSize, 8};
            break;
        }
        default:
            if (!typing::isNumeric(info.kind)) throw std::runtime_error("unsupported inline layout");
            break;
    }
    layoutStack.erase(id);
    layouts.emplace(id, result);
    return result;
}

std::vector<size_t> Builder::payloadOffsets(const ir::EnumCaseDefinition& definition) {
    std::vector<size_t> offsets;
    size_t offset = 0;
    for (const auto id : definition.payloadTypes) {
        const auto valueLayout = layout(id);
        offset = alignTo(offset, valueLayout.alignment);
        offsets.push_back(offset);
        offset += valueLayout.size;
    }
    return offsets;
}

// A dictionary literal places each value with `field_addr` on the entry struct, and the runtime finds it at the
// library's `valueOffset = alignTo(size_of<K>, align_of<V>)` within `entrySize = size_of<Entry<K, V>>` (decision
// 0027). Both are the target's layout, so assert here that they agree, including the runtime's entry-size formula,
// rather than let a disagreement corrupt entries at run time.
void Builder::checkDictionaryEntryLayout(const ir::StructureDefinition& definition, llvm::StructType* aggregate,
                                         const llvm::DataLayout& target) {
    // `Void` has no storage and needs no alignment (spec 20.12.5), as `size_of` and `align_of` answer.
    const auto size = [&](ir::TypeId id) -> uint64_t {
        return unit(id) ? 0 : target.getTypeAllocSize(llvmType(id)).getFixedValue();
    };
    const auto alignment = [&](ir::TypeId id) -> uint64_t {
        return unit(id) ? 1 : target.getABITypeAlign(llvmType(id)).value();
    };
    const auto key = definition.fields[0].type;
    const auto value = definition.fields[1].type;
    const auto valueOffset = alignTo(size(key), alignment(value));
    const auto entrySize = alignTo(valueOffset + size(value), std::max(alignment(key), alignment(value)));
    const auto* placed = target.getStructLayout(aggregate);
    // The backend's portable layout model must agree too: it answers every other size and offset question.
    const auto portable = layout(definition.type);
    const bool modelAgrees = portable.size == entrySize &&
            (unit(key) || layout(key).size == size(key)) &&
            (unit(value) || layout(value).alignment == alignment(value));
    if (placed->getElementOffset(1) != valueOffset || placed->getSizeInBytes() != entrySize || !modelAgrees) {
        report(DiagnosticId::invalidModule, {}, "dictionary entry '" + definition.name +
                "' is laid out at value offset " + std::to_string(placed->getElementOffset(1)) + ", size " +
                std::to_string(placed->getSizeInBytes()) + ", but the runtime's entry formula gives " +
                std::to_string(valueOffset) + " and " + std::to_string(entrySize));
        throw std::runtime_error("dictionary entry layout");
    }
}

void Builder::defineTypes() {
    // Opaque declarations break definition-order dependencies without allowing
    // recursive inline layouts, which are still rejected by layout().
    std::map<ir::TypeId, llvm::StructType*> aggregates;
    for (const auto& definition : source.structures) {
        aggregates.emplace(definition.type, llvm::StructType::create(context(),
                "joyeer.struct." + std::to_string(definition.type)));
    }
    for (const auto& definition : source.enumerations) {
        aggregates.emplace(definition.type, llvm::StructType::create(context(),
                "joyeer.enum." + std::to_string(definition.type)));
    }
    for (const auto& [id, aggregate] : aggregates) loweredTypes.emplace(id, aggregate);
    // The target's layout, which folds `size_of` and places every `field_addr` (the portable module has none yet).
    const llvm::DataLayout targetLayout(targetTriple.computeDataLayout());
    for (const auto& [id, aggregate] : aggregates) {
        if (const auto found = structures.find(id); found != structures.end()) {
            std::vector<llvm::Type*> fields;
            for (const auto& field : found->second->fields) fields.push_back(llvmType(field.type));
            aggregate->setBody(fields);
            layout(id);
        } else {
            const auto valueLayout = layout(id);
            aggregate->setBody({builder.getInt32Ty(),
                    llvm::ArrayType::get(builder.getInt64Ty(), (valueLayout.size - 8) / 8)});
        }
    }
    // Once every body is set: a key or value type may have a larger id than its entry.
    for (const auto& [id, aggregate] : aggregates) {
        if (const auto found = structures.find(id);
            found != structures.end() && found->second->role == ir::StructureRole::dictEntry) {
            checkDictionaryEntryLayout(*found->second, aggregate, targetLayout);
        }
    }
}

llvm::FunctionType* Builder::signatureType(
        const std::vector<std::pair<ir::TypeId, ir::ValueCategory>>& parameters, ir::TypeId result) {
    std::vector<llvm::Type*> types;
    for (const auto& [id, category] : parameters) {
        types.push_back(category == ir::ValueCategory::address ? pointer() : llvmType(id));
    }
    return llvm::FunctionType::get(unit(result) ? builder.getVoidTy() : llvmType(result), types, false);
}

std::vector<std::pair<ir::TypeId, ir::ValueCategory>> Builder::signatureParameters(ir::TypeId functionType) {
    const auto& info = type(functionType);
    std::vector<std::pair<ir::TypeId, ir::ValueCategory>> parameters;
    for (size_t index = 0; index < info.effects.size(); ++index) {
        const auto effect = info.effects[index];
        parameters.emplace_back(info.arguments[index],
                effect == syntax::AccessEffect::inout || effect == syntax::AccessEffect::initializing
                        ? ir::ValueCategory::address
                        : ir::ValueCategory::value);
    }
    return parameters;
}

llvm::FunctionType* Builder::signatureType(ir::TypeId functionType) {
    return signatureType(signatureParameters(functionType), type(functionType).arguments.back());
}

// A panic ends the process and nothing unwinds (spec 8), so no Joyeer function throws: `nounwind`. An address
// parameter is an `inout` or `initializing` argument, a `mutating` receiver or a deinit's value; the Law of
// Exclusivity (spec 4.4) gives the call the only access to that storage until it returns, so no other pointer
// reaches it: `noalias`. A C export takes scalars only (spec 19.2), so no C caller supplies one.
llvm::AttributeList Builder::signatureAttributes(
        const std::vector<std::pair<ir::TypeId, ir::ValueCategory>>& parameters) {
    auto attributes = llvm::AttributeList().addFnAttribute(context(), llvm::Attribute::NoUnwind);
    for (size_t index = 0; index < parameters.size(); ++index) {
        if (parameters[index].second == ir::ValueCategory::address) {
            attributes = attributes.addParamAttribute(context(), static_cast<unsigned>(index),
                    llvm::Attribute::NoAlias);
        }
    }
    return attributes;
}

llvm::AttributeList Builder::signatureAttributes(ir::TypeId functionType) {
    return signatureAttributes(signatureParameters(functionType));
}

llvm::Function* Builder::declareFunction(const ir::Function& function) {
    std::vector<std::pair<ir::TypeId, ir::ValueCategory>> parameters;
    for (const auto& parameter : function.parameters) {
        parameters.emplace_back(parameter.value.type, parameter.value.category);
    }
    auto* declared = llvm::Function::Create(signatureType(parameters, function.resultType),
            // Authorized runtime helpers and `--emit-object` definitions cross native boundaries
            // only through explicit C exports, `joyeer_main`, or callbacks.
            source.isRuntimeObject || options.internalizeFunctions || function.runtimeContext ||
                    function.nativeBinding.has_value()
                    ? llvm::GlobalValue::InternalLinkage : llvm::GlobalValue::ExternalLinkage,
            "joyeer_fn_" + std::to_string(function.id), module());
    declared->setAttributes(signatureAttributes(parameters));
    // A library array's element addressor is a bounds check and an address computation; every `a[i]`
    // calls it, so it is inlined even at -O0, where LLVM's default pipeline runs only this inliner
    // (decision 0026).
    if (function.elementAddressor || function.alwaysInline) declared->addFnAttr(llvm::Attribute::AlwaysInline);
    return declared;
}

llvm::GlobalVariable* Builder::declareDataSymbol(const std::string& symbol) {
    if (auto* existing = module().getNamedGlobal(symbol)) return existing;
    if (module().getNamedValue(symbol) != nullptr) {
        const auto message = "native symbol '" + symbol + "' is declared as both a function and a data symbol";
        report(DiagnosticId::conflictingNativeSymbol, {}, message);
        throw std::runtime_error(message);
    }
    // The type is a placeholder: only the symbol's address is ever taken.
    return new llvm::GlobalVariable(module(), builder.getInt8Ty(), false,
            llvm::GlobalValue::ExternalLinkage, nullptr, symbol);
}

llvm::Function* Builder::declareNativeFunction(const ir::Function& function) {
    std::vector<llvm::Type*> parameters;
    std::vector<typing::TypeKind> kinds;
    for (size_t index = 0; index < function.parameters.size(); ++index) {
        const auto& parameter = function.parameters[index];
        const auto kind = type(parameter.value.type).kind;
        if (function.nativeBinding->passesPointer(index)) {
            // A bare data pointer: no count follows.
            parameters.push_back(pointer());
            kinds.push_back(typing::TypeKind::voidType);
        } else if (parameter.isInitializing) {
            parameters.push_back(pointer());
            kinds.push_back(typing::TypeKind::voidType);
        } else if (kind == typing::TypeKind::string || isArrayRole(parameter.value.type)) {
            parameters.push_back(pointer());
            parameters.push_back(builder.getInt64Ty());
            kinds.push_back(typing::TypeKind::voidType);
            kinds.push_back(typing::TypeKind::integer);
        } else {
            parameters.push_back(llvmType(parameter.value.type));
            kinds.push_back(kind);
        }
    }
    auto* result = unit(function.resultType) ? builder.getVoidTy() : llvmType(function.resultType);
    return declareCFunction(function.nativeBinding->symbol, result, parameters,
            kinds, type(function.resultType).kind);
}

llvm::Function* Builder::declareDarwinFcntl() {
    auto* i32 = builder.getInt32Ty();
    return declareCFunction("fcntl", i32, {i32, i32},
            {typing::TypeKind::int32, typing::TypeKind::int32}, typing::TypeKind::int32, true);
}

llvm::Function* Builder::declareDarwinOpenAt() {
    using typing::TypeKind;
    auto* i32 = builder.getInt32Ty();
    return declareCFunction("openat", i32, {i32, pointer(), i32},
            {TypeKind::int32, TypeKind::voidType, TypeKind::int32}, TypeKind::int32, true);
}

llvm::Function* Builder::declareCFunction(std::string_view name, llvm::Type* result,
        llvm::ArrayRef<llvm::Type*> parameters,
        llvm::ArrayRef<typing::TypeKind> parameterKinds, typing::TypeKind resultKind, bool variadic) {
    const llvm::StringRef symbol(name.data(), name.size());
    auto* signature = llvm::FunctionType::get(result, parameters, variadic);
    const llvm::Triple& target = targetTriple;
    llvm::AttributeList attributes;
    if (resultKind == typing::TypeKind::never) {
        // A C function that does not return: the call site is followed by unreachable.
        attributes = attributes.addFnAttribute(context(), llvm::Attribute::NoReturn);
    }
    const auto returnExtension = cExtension(target, result, typing::isSignedInteger(resultKind));
    if (returnExtension != llvm::Attribute::None) {
        attributes = attributes.addRetAttribute(context(), returnExtension);
    }
    for (unsigned index = 0; index < parameters.size(); ++index) {
        const auto extension = cExtension(target, parameters[index],
                !parameterKinds.empty() && typing::isSignedInteger(parameterKinds[index]));
        if (extension != llvm::Attribute::None) {
            attributes = attributes.addParamAttribute(context(), index, extension);
        }
    }
    if (auto* existing = module().getFunction(symbol)) {
        bool compatible = existing->getAttributes().getRetAttrs() == attributes.getRetAttrs();
        for (unsigned index = 0; index < parameters.size(); ++index) {
            compatible &= existing->getAttributes().getParamAttrs(index) == attributes.getParamAttrs(index);
        }
        if (existing->getFunctionType() != signature ||
                existing->getCallingConv() != llvm::CallingConv::C || !compatible) {
            const auto binding = std::find_if(source.functions.begin(), source.functions.end(),
                    [name](const auto& function) {
                        return function.nativeBinding.has_value() && function.nativeBinding->symbol == name;
                    });
            const auto span = binding != source.functions.end() ? binding->nativeBinding->span
                    : currentFunction != nullptr && currentFunction->debugLocation.has_value()
                            ? currentFunction->debugLocation->span : SourceSpan {};
            const auto message = "conflicting C signatures for native symbol '" + std::string(name) + "'";
            report(DiagnosticId::conflictingNativeSymbol, span, message);
            throw std::runtime_error(message);
        }
        return existing;
    }
    if (module().getNamedValue(symbol) != nullptr) {
        const auto message = "native symbol '" + std::string(name) + "' is declared as both a function and a data symbol";
        report(DiagnosticId::conflictingNativeSymbol, {}, message);
        throw std::runtime_error(message);
    }
    auto* entry = llvm::Function::Create(
            signature, llvm::GlobalValue::ExternalLinkage, symbol, module());
    entry->setCallingConv(llvm::CallingConv::C);
    entry->setAttributes(attributes);
    return entry;
}

llvm::CallInst* Builder::call(std::string_view name, llvm::Type* result,
        llvm::ArrayRef<llvm::Value*> arguments) {
    std::vector<llvm::Type*> parameters;
    for (const auto* argument : arguments) parameters.push_back(argument->getType());
    auto* function = declareCFunction(name, result, parameters);
    auto* invocation = builder.CreateCall(function, arguments,
            result->isVoidTy() ? "" : temporary());
    invocation->setAttributes(function->getAttributes());
    return invocation;
}

llvm::Value* Builder::stack(llvm::Type* type, const llvm::Twine& name) {
    // All allocas execute once, even if the Joyeer entry block has back edges.
    // Stores and debug declarations remain at their original execution sites.
    llvm::IRBuilder<llvm::NoFolder> allocationBuilder(prologue, prologue->begin());
    auto* allocation = allocationBuilder.CreateAlloca(type, nullptr,
            name.isTriviallyEmpty() ? llvm::Twine(temporary()) : name);
    allocation->setDebugLoc(builder.getCurrentDebugLocation());
    return allocation;
}

llvm::Value* Builder::spill(llvm::Value* value) {
    auto* address = stack(value->getType());
    builder.CreateStore(value, address);
    return address;
}

llvm::Value* Builder::field(llvm::Type* type, llvm::Value* address, unsigned index) {
    return builder.CreateInBoundsGEP(type, address,
            {integer(0, 32), integer(index, 32)}, temporary());
}

llvm::Value* Builder::bytes(llvm::Value* address, llvm::Value* offset) {
    return builder.CreateInBoundsGEP(builder.getInt8Ty(), address, offset, temporary());
}

llvm::Value* Builder::payload(llvm::Type* type, llvm::Value* address, size_t offset) {
    auto* base = builder.CreateInBoundsGEP(type, address,
            {integer(0, 32), integer(1, 32), integer(0, 32)}, temporary());
    return offset == 0 ? base : bytes(base, integer(offset));
}

llvm::Value* Builder::stringLiteral(std::string_view text, bool terminate) {
    if (terminate) {
        const auto found = panicMessages.find(std::string(text));
        if (found != panicMessages.end()) return found->second;
    }
    auto* data = llvm::ConstantDataArray::getString(context(),
            llvm::StringRef(text.data(), text.size()), terminate);
    auto* global = new llvm::GlobalVariable(module(), data->getType(), true,
            llvm::GlobalValue::PrivateLinkage, data,
            std::string(terminate ? ".joyeer.panic." : ".joyeer.string.") + std::to_string(nextString++));
    global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    global->setAlignment(llvm::Align(1));
    if (terminate) {
        panicMessages.emplace(std::string(text), global);
        return global;
    }
    auto* stringType = llvm::StructType::getTypeByName(context(), "joyeer.string");
    if (stringType == nullptr) {
        stringType = llvm::StructType::create(context(), {pointer(), builder.getInt64Ty()}, "joyeer.string");
    }
    return llvm::ConstantStruct::get(stringType, {global, integer(text.size())});
}

} // namespace joyeer::llvmbackend::native