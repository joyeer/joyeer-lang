// Calls: the function a direct call reaches (a function, a generic instance or a protocol
// witness), calls through function values, the per-parameter argument conventions, and struct
// construction through the synthesized initializer.

#include "internal.h"

#include "compiler/frontend/intrinsics.h"

#include <algorithm>
#include <iterator>

namespace joyeer::lowering::detail {

std::optional<ir::Value> Builder::lowerCall(const syntax::CallExprSyntax::Ptr& expression) {
    const auto target = model->callTarget(expression);
    if (!target.has_value()) {
        const auto calleeType = typeOf(expression->callee);
        const auto* record = calleeType.has_value() ? model->types().type(*calleeType) : nullptr;
        if (record != nullptr && record->kind == typing::TypeKind::function) {
            return lowerFunctionValueCall(expression, *calleeType);
        }
        report(
                DiagnosticId::missingSymbol,
                expression->span,
                "call target has no resolved symbol");
        return std::nullopt;
    }

    const auto* targetSymbol = model->semanticModel()->symbol(*target);
    if (targetSymbol != nullptr &&
        targetSymbol->kind == semantic::SymbolKind::synthesizedInitializer) {
        return lowerStructConstruction(expression, *target);
    }
    if (targetSymbol != nullptr &&
        (targetSymbol->kind == semantic::SymbolKind::enumCase ||
         targetSymbol->kind == semantic::SymbolKind::builtinEnumCase)) {
        const auto type = typeOf(expression);
        if (!type.has_value()) return std::nullopt;
        return lowerEnumArguments(
                *type, *target, expression->arguments, expression->span);
    }
    if (targetSymbol != nullptr &&
        targetSymbol->kind == semantic::SymbolKind::builtinFunction &&
        intrinsic::isLayoutIntrinsic(targetSymbol->name)) {
        return lowerLayoutIntrinsic(expression, targetSymbol->name);
    }
    if (targetSymbol != nullptr &&
        targetSymbol->kind == semantic::SymbolKind::builtinMember &&
        targetSymbol->name == "utf8") {
        return lowerStringUtf8(expression);
    }
    if (const auto builtin = lowerBuiltinEqualsRequirement(expression, targetSymbol)) return *builtin;
    const auto calleeId = calledFunction(expression, *target, targetSymbol);
    std::vector<ir::Parameter> divergingParameters;
    if (!calleeId.has_value()) {
        // Evaluate the checked operands with normal ownership even when no call can be emitted.
        const auto* generic = model->genericCall(expression);
        const auto* declared = model->callable(*target);
        const auto* parameters = generic == nullptr ? nullptr : model->genericParameters(generic->callee);
        bool diverges = std::any_of(expression->arguments.begin(), expression->arguments.end(),
                [&](const auto& argument) { return typeOf(argument->value) == model->types().neverType(); });
        if (!diverges && targetSymbol != nullptr && targetSymbol->callable.has_value()) {
            for (const auto& param : targetSymbol->callable->parameters) {
                if (param.required || !param.declaration.has_value()) continue;
                const auto declNode = model->semanticModel()->node(*param.declaration);
                if (declNode != nullptr && declNode->kind == syntax::Kind::parameterDecl) {
                    const auto pDecl = std::static_pointer_cast<syntax::ParameterDeclSyntax>(declNode);
                    if (pDecl->defaultValue != nullptr &&
                        model->typeOf(pDecl->defaultValue) == model->types().neverType()) {
                        diverges = true;
                        break;
                    }
                }
            }
        }
        if (!diverges || targetSymbol == nullptr || !targetSymbol->callable.has_value() ||
            declared == nullptr || parameters == nullptr || parameters->size() != generic->arguments.size() ||
            declared->parameters.size() != targetSymbol->callable->parameters.size()) {
            report(DiagnosticId::missingSymbol, expression->span, "call target has no IR function declaration");
            return std::nullopt;
        }
        std::unordered_map<semantic::SymbolId, typing::TypeId> substitution;
        for (size_t index = 0; index < parameters->size(); ++index) {
            substitution.emplace((*parameters)[index], substituted(generic->arguments[index]));
        }
        const auto add = [&](typing::TypeId type, syntax::AccessEffect effect) {
            ir::Parameter parameter;
            parameter.value.type = model->types().substitute(type, substitution);
            parameter.value.category = effect == syntax::AccessEffect::inout ||
                    effect == syntax::AccessEffect::initializing
                    ? ir::ValueCategory::address : ir::ValueCategory::value;
            parameter.isConsuming = effect == syntax::AccessEffect::consuming;
            divergingParameters.push_back(parameter);
        };
        if (declared->receiverType.has_value() && targetSymbol->callable->receiver.has_value()) {
            add(*declared->receiverType, targetSymbol->callable->receiver->access);
        }
        for (size_t index = 0; index < declared->parameters.size(); ++index) {
            add(declared->parameters[index], targetSymbol->callable->parameters[index].access);
        }
    }

    // Build generic substitution for the callee if it is a generic function or generic-type method,
    // so omitted default expressions evaluate with the concrete call's type arguments (decision 0045).
    std::unordered_map<semantic::SymbolId, typing::TypeId> calleeSubstitution;
    bool hasCalleeSubstitution = false;
    if (const auto* generic = model->genericCall(expression)) {
        if (const auto* genericParams = model->genericParameters(generic->callee);
            genericParams != nullptr && genericParams->size() == generic->arguments.size()) {
            for (size_t index = 0; index < genericParams->size(); ++index) {
                calleeSubstitution.emplace((*genericParams)[index], substituted(generic->arguments[index]));
            }
            hasCalleeSubstitution = true;
        }
    }

    // Map supplied labeled arguments to parameter indices so supplied arguments and omitted
    // defaults evaluate in interleaved parameter declaration order (decision 0045).
    const size_t receivers = targetSymbol != nullptr && targetSymbol->kind == semantic::SymbolKind::method ? 1 : 0;
    const size_t paramCount = targetSymbol != nullptr && targetSymbol->callable.has_value()
            ? targetSymbol->callable->parameters.size()
            : expression->arguments.size();
    std::vector<std::optional<size_t>> argForParam(paramCount, std::nullopt);
    if (targetSymbol != nullptr && targetSymbol->callable.has_value()) {
        const auto& callableParams = targetSymbol->callable->parameters;
        for (size_t argIndex = 0; argIndex < expression->arguments.size(); ++argIndex) {
            const auto& argument = expression->arguments[argIndex];
            if (argument->label != nullptr) {
                for (size_t pIdx = 0; pIdx < callableParams.size(); ++pIdx) {
                    if (callableParams[pIdx].label.has_value() &&
                        *callableParams[pIdx].label == argument->label->rawValue) {
                        argForParam[pIdx] = argIndex;
                        break;
                    }
                }
            } else if (argIndex < paramCount) {
                argForParam[argIndex] = argIndex;
            }
        }
    } else {
        for (size_t argIndex = 0; argIndex < expression->arguments.size(); ++argIndex) {
            argForParam[argIndex] = argIndex;
        }
    }

    std::vector<ir::ValueId> arguments;
    std::vector<ir::Value> consumedArguments;
    const auto& parameters = calleeId.has_value() ? module->functions[*calleeId].parameters : divergingParameters;

    if (receivers == 1) {
        if (expression->callee->kind != syntax::Kind::memberExpr) {
            report(
                    DiagnosticId::unsupportedSyntax,
                    expression->span,
                    "a method call requires a receiver expression");
            return std::nullopt;
        }
        const auto member =
                std::static_pointer_cast<syntax::MemberExprSyntax>(expression->callee);
        const auto* parameter = !parameters.empty() ? &parameters[0] : nullptr;
        const auto value = lowerCallOperand(
                member->base,
                member->base->span,
                parameter != nullptr && parameter->value.category == ir::ValueCategory::address,
                parameter != nullptr && parameter->isConsuming,
                parameter != nullptr && !parameter->acceptsAnyType
                        ? std::optional<typing::TypeId>(parameter->value.type)
                        : std::nullopt,
                consumedArguments,
                true);
        if (!value.has_value()) return std::nullopt;
        arguments.push_back(value->id);
    }

    for (size_t pIdx = 0; pIdx < paramCount; ++pIdx) {
        const size_t irIndex = receivers + pIdx;
        const auto* parameter = irIndex < parameters.size() ? &parameters[irIndex] : nullptr;
        const bool expectsAddress = parameter != nullptr && parameter->value.category == ir::ValueCategory::address;
        const bool consumesValue = parameter != nullptr && parameter->isConsuming;
        const auto paramType = parameter != nullptr && !parameter->acceptsAnyType
                ? std::optional<typing::TypeId>(parameter->value.type)
                : std::nullopt;

        if (argForParam[pIdx].has_value()) {
            const auto& argument = expression->arguments[*argForParam[pIdx]];
            const auto value = lowerCallOperand(
                    argument->value,
                    argument->span,
                    expectsAddress,
                    consumesValue,
                    paramType,
                    consumedArguments,
                    !model->isOwnedArgumentContext(*target, pIdx) || movesArgument(*argument));
            if (!value.has_value()) return std::nullopt;
            arguments.push_back(value->id);
            continue;
        }

        if (expression->trailingBlock != nullptr && pIdx + 1 == paramCount) {
            const auto* collectInfo = model->collectBlockInfo(expression);
            if (collectInfo == nullptr) {
                report(DiagnosticId::missingType, expression->trailingBlock->span,
                       "trailing '@collect' block has no type metadata");
                return std::nullopt;
            }
            const auto value = lowerCollectBlock(
                    expression, *collectInfo, consumesValue, consumedArguments);
            if (!value.has_value()) return std::nullopt;
            arguments.push_back(value->id);
            continue;
        }

        // Omitted parameter: evaluate its default expression at the call site.
        const auto declId = targetSymbol != nullptr && targetSymbol->callable.has_value() &&
                pIdx < targetSymbol->callable->parameters.size()
                ? targetSymbol->callable->parameters[pIdx].declaration
                : std::optional<semantic::NodeId>();
        const auto declNode = declId.has_value()
                ? model->semanticModel()->node(*declId)
                : syntax::NodePtr();
        if (declNode == nullptr || declNode->kind != syntax::Kind::parameterDecl) {
            report(DiagnosticId::missingSymbol, expression->span,
                   "omitted parameter has no default expression");
            return std::nullopt;
        }
        const auto paramDecl = std::static_pointer_cast<syntax::ParameterDeclSyntax>(declNode);
        if (paramDecl->defaultValue == nullptr) {
            report(DiagnosticId::missingSymbol, expression->span,
                   "omitted parameter has no default expression");
            return std::nullopt;
        }
        const auto previousDefaultSpan = defaultEvalSpan;
        const auto previousSubstitution = activeSubstitution;
        const auto* previousNoncopyableSpans = currentNoncopyableSpans;
        defaultEvalSpan = expression->span;
        if (hasCalleeSubstitution) activeSubstitution = &calleeSubstitution;
        currentNoncopyableSpans = nullptr;
        const auto value = lowerCallOperand(
                paramDecl->defaultValue,
                paramDecl->defaultValue->span,
                expectsAddress,
                consumesValue,
                paramType,
                consumedArguments,
                true);
        currentNoncopyableSpans = previousNoncopyableSpans;
        activeSubstitution = previousSubstitution;
        defaultEvalSpan = previousDefaultSpan;
        if (!value.has_value()) return std::nullopt;
        arguments.push_back(value->id);
    }
    if (!calleeId.has_value()) {
        report(DiagnosticId::unsupportedSyntax, expression->span, "a diverging call argument unexpectedly returned");
        return std::nullopt;
    }
    auto instruction = makeInstruction(ir::Opcode::call, expression->span);
    instruction.callee = *calleeId;
    return finishCall(expression, std::move(instruction), std::move(arguments), consumedArguments);
}

// The IR function of `requirement`'s witness for `base`: an instance when the witness is declared in a generic
// type (decision 0022), else the witness's own function.
std::optional<ir::FunctionId> Builder::witnessFunction(typing::TypeId base, semantic::SymbolId requirement) {
    const auto witness = model->witness(base, requirement);
    if (!witness.has_value()) return std::nullopt;
    if (model->genericParameters(*witness) != nullptr) {
        const auto* receiver = model->types().type(base);
        if (receiver == nullptr) return std::nullopt;
        const auto instance = model->instanceIndex(*witness, receiver->arguments);
        if (!instance.has_value() || *instance >= instanceFunctions.size() ||
            instanceFunctions[*instance] == ir::invalidFunctionId) {
            return std::nullopt;
        }
        return instanceFunctions[*instance];
    }
    const auto found = functions.find(*witness);
    if (found == functions.end()) return std::nullopt;
    return found->second;
}

// The IR function a direct call reaches: an instance for a call of a generic function, the
// witness for a requirement call on a type parameter (decision 0021), else the target.
std::optional<ir::FunctionId> Builder::calledFunction(
        const syntax::CallExprSyntax::Ptr& expression,
        semantic::SymbolId target,
        const semantic::Symbol* targetSymbol) {
    if (const auto* call = model->genericCall(expression)) {
        std::vector<typing::TypeId> arguments;
        for (const auto argument : call->arguments) arguments.push_back(substituted(argument));
        const auto instance = model->instanceIndex(call->callee, arguments);
        if (!instance.has_value() || *instance >= instanceFunctions.size() ||
            instanceFunctions[*instance] == ir::invalidFunctionId) {
            return std::nullopt;
        }
        return instanceFunctions[*instance];
    }
    const auto* owner = targetSymbol != nullptr && targetSymbol->containingSymbol.has_value()
            ? model->semanticModel()->symbol(*targetSymbol->containingSymbol)
            : nullptr;
    if (owner != nullptr && owner->kind == semantic::SymbolKind::protocol &&
        expression->callee->kind == syntax::Kind::memberExpr) {
        const auto base = typeOf(std::static_pointer_cast<syntax::MemberExprSyntax>(expression->callee)->base);
        return base.has_value() ? witnessFunction(*base, target) : std::nullopt;
    }
    return demandFunction(target);
}

// One argument of a call: an address for `inout` and `initializing`, a moved value for `consuming`,
// otherwise a value coerced to the parameter type. An owned consumed value is added to
// `consumedArguments`, to be acquired once every argument is evaluated.
std::optional<ir::Value> Builder::lowerCallOperand(
        const syntax::ExprPtr& operand,
        SourceSpan span,
        bool expectsAddress,
        bool consumesValue,
        std::optional<typing::TypeId> parameterType,
        std::vector<ir::Value>& consumedArguments,
        bool movesSource) {
    std::optional<ir::Value> value;
    if (expectsAddress) {
        value = lowerAddress(operand);
    } else if (consumesValue && movesSource && isAddressable(operand)) {
        const auto address = lowerAddress(operand);
        if (address.has_value()) {
            value = emitValue(
                    ir::Opcode::take,
                    address->type,
                    ir::ValueCategory::value,
                    { address->id },
                    span);
        }
    } else {
        value = lowerExpression(operand);
    }
    if (!value.has_value() || currentBlockTerminated()) return std::nullopt;
    if (!expectsAddress && parameterType.has_value()) {
        value = coerce(*value, *parameterType, operand->span);
        if (!value.has_value()) return std::nullopt;
    }
    if (consumesValue && requiresDestroy(value->type)) {
        value = prepareOwned(*value, span);
        if (!value.has_value()) return std::nullopt;
        consumedArguments.push_back(*value);
    }
    return value;
}

// `f(a, &b)` or `(s.f)(a)` (spec 5.6.1): the callee is evaluated first to a copy, then the arguments
// by the function type's effects.
std::optional<ir::Value> Builder::lowerFunctionValueCall(
        const syntax::CallExprSyntax::Ptr& expression,
        typing::TypeId calleeType) {
    const auto* record = model->types().type(calleeType);
    const auto parameters = record->arguments;
    const auto effects = record->effects;
    const auto callee = lowerExpression(expression->callee);
    if (!callee.has_value()) return std::nullopt;
    std::vector<ir::ValueId> arguments { callee->id };
    std::vector<ir::Value> consumedArguments;
    for (size_t index = 0; index < expression->arguments.size() && index < effects.size(); ++index) {
        const auto& argument = expression->arguments[index];
        const auto effect = effects[index];
        const auto value = lowerCallOperand(
                argument->value,
                argument->span,
                effect == syntax::AccessEffect::inout || effect == syntax::AccessEffect::initializing,
                effect == syntax::AccessEffect::consuming,
                parameters[index],
                consumedArguments);
        if (!value.has_value()) return std::nullopt;
        arguments.push_back(value->id);
    }
    return finishCall(
            expression,
            makeInstruction(ir::Opcode::callIndirect, expression->span),
            std::move(arguments),
            consumedArguments);
}

// Emits a call whose operands are lowered: acquires the consumed arguments, then gives the result
// a value, or ends the block after a `Never` call.
std::optional<ir::Value> Builder::finishCall(
        const syntax::CallExprSyntax::Ptr& expression,
        ir::Instruction instruction,
        std::vector<ir::ValueId> arguments,
        const std::vector<ir::Value>& consumedArguments) {
    for (const auto& argument : consumedArguments) {
        if (!acquireOwned(argument, expression->span).has_value()) return std::nullopt;
    }
    instruction.operands = std::move(arguments);
    const auto type = typeOf(expression);
    if (type.has_value() && *type != model->types().voidType() &&
        *type != model->types().neverType()) {
        instruction.result = makeValue(*type, ir::ValueCategory::value);
    }
    const auto result = instruction.result;
    emit(std::move(instruction));
    if (type == model->types().neverType()) {
        emit(makeInstruction(ir::Opcode::unreachable, expression->span));
        return std::nullopt;
    }
    if (result.has_value()) {
        recordValue(
            *result,
            requiresDestroy(result->type)
                ? ValueOwnership::owned
                : ValueOwnership::trivial);
    }
    if (type == model->types().voidType()) return emitUnit(expression->span);
    return result;
}

std::optional<ir::Value> Builder::lowerStructConstruction(
        const syntax::CallExprSyntax::Ptr& expression,
        semantic::SymbolId initializer) {
    const auto* initializerSymbol = model->semanticModel()->symbol(initializer);
    const auto type = typeOf(expression);
    if (initializerSymbol == nullptr || !initializerSymbol->containingSymbol.has_value() ||
        !type.has_value()) {
        report(
                DiagnosticId::missingSymbol,
                expression->span,
                "struct initializer has no containing structure or result type");
        return std::nullopt;
    }
    const auto structure = std::find_if(
            module->structures.begin(),
            module->structures.end(),
            [initializerSymbol, &type](const auto& candidate) {
                return candidate.symbol == *initializerSymbol->containingSymbol &&
                        candidate.type == *type;
            });
    if (structure == module->structures.end()) {
        report(
                DiagnosticId::missingSymbol,
                expression->span,
                "struct initializer has no IR structure definition");
        return std::nullopt;
    }

    // Map supplied labeled arguments to fields, then evaluate supplied arguments and omitted field
    // defaults in interleaved field declaration order (decision 0045 S1).
    std::vector<std::optional<size_t>> argForField(structure->fields.size(), std::nullopt);
    for (size_t argIndex = 0; argIndex < expression->arguments.size(); ++argIndex) {
        const auto& argument = expression->arguments[argIndex];
        if (argument->label == nullptr) continue;
        const auto field = std::find_if(
                structure->fields.begin(),
                structure->fields.end(),
                [&argument](const auto& candidate) {
                    return candidate.name == argument->label->rawValue;
                });
        if (field == structure->fields.end()) continue;
        argForField[static_cast<size_t>(std::distance(structure->fields.begin(), field))] = argIndex;
    }

    std::unordered_map<semantic::SymbolId, typing::TypeId> structSubstitution;
    bool hasStructSubstitution = false;
    if (const auto* typeRecord = model->types().type(*type);
        typeRecord != nullptr && !typeRecord->arguments.empty()) {
        if (const auto* genericParams = model->genericParameters(structure->symbol);
            genericParams != nullptr && genericParams->size() == typeRecord->arguments.size()) {
            for (size_t i = 0; i < genericParams->size(); ++i) {
                structSubstitution.emplace((*genericParams)[i], typeRecord->arguments[i]);
            }
            hasStructSubstitution = true;
        }
    }

    std::vector<std::optional<ir::Value>> fieldValues(structure->fields.size());
    for (size_t index = 0; index < fieldValues.size(); ++index) {
        if (argForField[index].has_value()) {
            const auto& argument = expression->arguments[*argForField[index]];
            const auto value = prepareOperand(
                    argument->value, structure->fields[index].type, movesArgument(*argument));
            if (!value.has_value()) return std::nullopt;
            fieldValues[index] = *value;
            continue;
        }
        if (structure->fields[index].name == ir::liveFieldName) {
            auto live = makeInstruction(ir::Opcode::literal, expression->span, true);
            live.integerValue = 1;
            live.result = makeValue(structure->fields[index].type, ir::ValueCategory::value);
            fieldValues[index] = *live.result;
            emit(std::move(live));
            recordValue(*fieldValues[index], ValueOwnership::trivial);
            continue;
        }
        const auto* fieldSymbol = model->semanticModel()->symbol(
                structure->fields[index].symbol);
        const auto& declaration = fieldSymbol != nullptr &&
                fieldSymbol->declaration.has_value()
                ? model->semanticModel()->node(*fieldSymbol->declaration)
                : syntax::NodePtr();
        if (declaration == nullptr ||
            declaration->kind != syntax::Kind::structFieldDecl) {
            report(
                    DiagnosticId::missingSymbol,
                    expression->span,
                    "omitted struct field has no default initializer");
            return std::nullopt;
        }
        const auto fieldDeclaration =
                std::static_pointer_cast<syntax::StructFieldDeclSyntax>(declaration);
        const auto previousDefaultSpan = defaultEvalSpan;
        const auto previousSubstitution = activeSubstitution;
        const auto* previousNoncopyableSpans = currentNoncopyableSpans;
        defaultEvalSpan = expression->span;
        if (hasStructSubstitution) activeSubstitution = &structSubstitution;
        currentNoncopyableSpans = nullptr;
        const auto value = prepareOperand(
                fieldDeclaration->initializer, structure->fields[index].type);
        currentNoncopyableSpans = previousNoncopyableSpans;
        activeSubstitution = previousSubstitution;
        defaultEvalSpan = previousDefaultSpan;
        if (!value.has_value()) {
            if (currentBlockTerminated()) return std::nullopt;
            report(
                    DiagnosticId::unsupportedSyntax,
                    fieldDeclaration->span,
                    "struct field default could not be lowered");
            return std::nullopt;
        }
        fieldValues[index] = *value;
    }

    auto instruction = makeInstruction(ir::Opcode::constructStruct, expression->span);
    instruction.result = makeValue(*type, ir::ValueCategory::value);
    instruction.symbol = structure->symbol;
    for (size_t index = 0; index < fieldValues.size(); ++index) {
        const auto value = acquireOwned(*fieldValues[index], expression->span);
        if (!value.has_value()) return std::nullopt;
        instruction.operands.push_back(value->id);
    }
    const auto result = *instruction.result;
    emit(std::move(instruction));
    recordValue(result, ValueOwnership::owned);
    return result;
}

std::optional<ir::Value> Builder::lowerCollectBlock(
        const syntax::CallExprSyntax::Ptr& expression,
        const typing::CollectBlockInfo& collectInfo,
        bool consumesValue,
        std::vector<ir::Value>& consumedArguments) {
    const auto block = expression->trailingBlock;
    const auto arrayType = substituted(collectInfo.arrayType);
    const auto elementType = substituted(collectInfo.elementType);
    const auto* arrayRec = model->types().type(arrayType);
    if (arrayRec == nullptr || !model->isArrayRoleType(arrayType) || arrayRec->arguments.size() != 1) {
        report(DiagnosticId::missingType, block->span, "'@collect' target is not an array type");
        return std::nullopt;
    }
    const auto literalMethod = model->arrayRoleMethod(arrayType, semantic::LibraryRole::arrayLiteral);
    const auto literalInstance = literalMethod.has_value()
            ? model->instanceIndex(*literalMethod, arrayRec->arguments)
            : std::nullopt;
    if (!literalInstance.has_value() || *literalInstance >= instanceFunctions.size() ||
        instanceFunctions[*literalInstance] == ir::invalidFunctionId) {
        report(DiagnosticId::missingSymbol, block->span,
               "the array literal method for '@collect' has no lowered instance");
        return std::nullopt;
    }

    auto zeroCount = makeInstruction(ir::Opcode::literal, block->span, true);
    zeroCount.integerValue = 0;
    zeroCount.result = makeValue(model->types().intType(), ir::ValueCategory::value);
    const auto countVal = *zeroCount.result;
    emit(std::move(zeroCount));
    recordValue(countVal, ValueOwnership::trivial);

    const auto receiverStorage = emitValue(
            ir::Opcode::stackAllocate, arrayType, ir::ValueCategory::address, {}, block->span,
            std::nullopt, true);
    auto zeroInit = makeInstruction(ir::Opcode::zeroInitialize, block->span, true);
    zeroInit.operands = { receiverStorage.id };
    emit(std::move(zeroInit));
    const auto receiver = emitValue(
            ir::Opcode::load, arrayType, ir::ValueCategory::value, { receiverStorage.id }, block->span,
            std::nullopt, true);
    recordValue(receiver, ValueOwnership::owned);
    const auto ownedReceiver = acquireOwned(receiver, block->span);
    if (!ownedReceiver.has_value()) return std::nullopt;

    auto stackStorage = makeInstruction(ir::Opcode::stackBlock, block->span, true);
    stackStorage.integerValue = static_cast<int64_t>(elementType);
    stackStorage.operands = { countVal.id };
    stackStorage.result = makeValue(model->types().intType(), ir::ValueCategory::value);
    const auto blockPtr = *stackStorage.result;
    emit(std::move(stackStorage));
    recordValue(blockPtr, ValueOwnership::trivial);

    auto makeEmpty = makeInstruction(ir::Opcode::call, block->span);
    makeEmpty.callee = instanceFunctions[*literalInstance];
    makeEmpty.operands = { ownedReceiver->id, blockPtr.id, countVal.id };
    makeEmpty.result = makeValue(arrayType, ir::ValueCategory::value);
    const auto emptyArray = *makeEmpty.result;
    emit(std::move(makeEmpty));
    recordValue(emptyArray, ValueOwnership::owned);

    const auto ownedEmpty = acquireOwned(emptyArray, block->span);
    if (!ownedEmpty.has_value()) return std::nullopt;
    const auto itemsSlot = emitValue(
            ir::Opcode::stackAllocate, arrayType, ir::ValueCategory::address, {}, block->span,
            std::nullopt, true);
    emitRawStore(*ownedEmpty, itemsSlot, block->span);
    registerOwnedStorage(itemsSlot);

    const CollectLowerTarget target { itemsSlot, elementType, arrayType };
    lowerCollectBlockItems(block, target);
    if (currentBlockTerminated()) return std::nullopt;

    if (consumesValue) {
        const auto taken = emitValue(
                ir::Opcode::take, arrayType, ir::ValueCategory::value, { itemsSlot.id }, block->span,
                std::nullopt, true);
        consumedArguments.push_back(taken);
        return taken;
    }
    return emitValue(
            ir::Opcode::load, arrayType, ir::ValueCategory::value, { itemsSlot.id }, block->span,
            std::nullopt, true);
}

void Builder::lowerCollectBlockItems(
        const syntax::BlockExprSyntax::Ptr& block,
        const CollectLowerTarget& target) {
    if (block == nullptr) return;
    DebugScopeGuard blockDebugScope(
            currentDebugScope,
            debugScopeForNode(block, currentFunctionId));
    pushScope();
    for (const auto& item : block->items) {
        if (currentBlockTerminated()) break;
        lowerCollectItem(item, target);
    }
    if (currentBlockTerminated()) {
        discardScopeAfterTerminator();
    } else {
        cleanupAndPopScope(block->span);
    }
}

void Builder::lowerCollectIf(
        const syntax::IfExprSyntax::Ptr& expression,
        const CollectLowerTarget& target) {
    const auto condition = lowerExpression(expression->condition);
    if (!condition.has_value() || currentBlockTerminated()) return;

    const auto thenBlock = createBlock("collect.if.then");
    const auto elseBlock = expression->elseBranch != nullptr
            ? std::optional<ir::BlockId>(createBlock("collect.if.else"))
            : std::nullopt;
    const auto mergeBlock = createBlock("collect.if.merge");
    emitConditionalBranch(*condition, thenBlock, elseBlock.value_or(mergeBlock), expression->condition->span);

    bool hasMergePredecessor = !elseBlock.has_value();

    switchToBlock(thenBlock);
    lowerCollectBlockItems(expression->thenBranch, target);
    if (!currentBlockTerminated()) {
        emitBranch(mergeBlock, expression->thenBranch->span);
        hasMergePredecessor = true;
    }

    if (elseBlock.has_value()) {
        switchToBlock(*elseBlock);
        if (expression->elseBranch->kind == syntax::Kind::ifExpr) {
            lowerCollectIf(
                    std::static_pointer_cast<syntax::IfExprSyntax>(expression->elseBranch),
                    target);
        } else if (expression->elseBranch->kind == syntax::Kind::blockExpr) {
            lowerCollectBlockItems(
                    std::static_pointer_cast<syntax::BlockExprSyntax>(expression->elseBranch),
                    target);
        } else {
            lowerCollectItem(expression->elseBranch, target);
        }
        if (!currentBlockTerminated()) {
            emitBranch(mergeBlock, expression->elseBranch->span);
            hasMergePredecessor = true;
        }
    }

    switchToBlock(mergeBlock);
    if (!hasMergePredecessor) {
        emit(makeInstruction(ir::Opcode::unreachable, expression->span));
    }
}

void Builder::lowerCollectItem(
        const syntax::NodePtr& item,
        const CollectLowerTarget& target) {
    if (item == nullptr) return;
    switch (item->kind) {
        case syntax::Kind::bindingDecl:
            lowerBinding(std::static_pointer_cast<syntax::BindingDeclSyntax>(item));
            return;
        case syntax::Kind::whileStmt:
            lowerWhile(std::static_pointer_cast<syntax::WhileStmtSyntax>(item), &target);
            return;
        case syntax::Kind::breakStmt:
        case syntax::Kind::continueStmt:
            lowerLoopControl(item);
            return;
        case syntax::Kind::blockExpr:
            lowerCollectBlockItems(
                    std::static_pointer_cast<syntax::BlockExprSyntax>(item), target);
            return;
        case syntax::Kind::ifExpr:
            lowerCollectIf(std::static_pointer_cast<syntax::IfExprSyntax>(item), target);
            return;
        case syntax::Kind::matchExpr:
            (void) lowerMatch(std::static_pointer_cast<syntax::MatchExprSyntax>(item), &target);
            return;
        default:
            break;
    }

    const auto expression = std::dynamic_pointer_cast<syntax::ExprSyntax>(item);
    if (expression == nullptr) return;

    const auto kind = model->collectItemKind(expression).value_or(typing::CollectItemKind::discard);
    if (kind == typing::CollectItemKind::discard) {
        (void) lowerExpression(expression);
        return;
    }

    const auto resolveArrayHelper = [&](semantic::LibraryRole role) -> std::optional<ir::FunctionId> {
        const auto* arrayRec = model->types().type(target.arrayType);
        const auto method = model->arrayRoleMethod(target.arrayType, role);
        const auto instance = method.has_value() && arrayRec != nullptr
                ? model->instanceIndex(*method, arrayRec->arguments)
                : std::nullopt;
        if (!instance.has_value() || *instance >= instanceFunctions.size() ||
            instanceFunctions[*instance] == ir::invalidFunctionId) {
            report(DiagnosticId::missingSymbol, expression->span,
                   "the '@collect' array helper has no lowered instance");
            return std::nullopt;
        }
        return instanceFunctions[*instance];
    };

    const auto isExplicitConsume = [](const syntax::ExprPtr& expr) -> bool {
        auto cur = expr;
        while (cur != nullptr && cur->kind == syntax::Kind::parenthesizedExpr) {
            cur = std::static_pointer_cast<syntax::ParenthesizedExprSyntax>(cur)->expression;
        }
        if (cur == nullptr || cur->kind != syntax::Kind::accessExpr) return false;
        const auto access = std::static_pointer_cast<syntax::AccessExprSyntax>(cur);
        return access->marker != nullptr && access->marker->kind == kwConsume;
    };

    if (kind == typing::CollectItemKind::append) {
        const auto callee = resolveArrayHelper(semantic::LibraryRole::arrayAppend);
        if (!callee.has_value()) return;
        std::vector<ir::Value> elemConsumed;
        const auto value = lowerCallOperand(
                expression, expression->span, false, true, target.elementType, elemConsumed,
                isExplicitConsume(expression));
        if (!value.has_value() || currentBlockTerminated()) return;
        for (const auto& consumed : elemConsumed) {
            if (!acquireOwned(consumed, expression->span).has_value()) return;
        }
        auto call = makeInstruction(ir::Opcode::call, expression->span);
        call.callee = *callee;
        call.operands = { target.slot.id, value->id };
        emit(std::move(call));
        return;
    }

    if (kind == typing::CollectItemKind::spliceMove) {
        const auto callee = resolveArrayHelper(semantic::LibraryRole::arraySpliceMove);
        if (!callee.has_value()) return;
        std::vector<ir::Value> srcConsumed;
        const auto value = lowerCallOperand(
                expression, expression->span, false, true, target.arrayType, srcConsumed,
                isExplicitConsume(expression));
        if (!value.has_value() || currentBlockTerminated()) return;
        for (const auto& consumed : srcConsumed) {
            if (!acquireOwned(consumed, expression->span).has_value()) return;
        }
        auto call = makeInstruction(ir::Opcode::call, expression->span);
        call.callee = *callee;
        call.operands = { target.slot.id, value->id };
        emit(std::move(call));
        return;
    }

    if (kind == typing::CollectItemKind::spliceCopy) {
        const auto callee = resolveArrayHelper(semantic::LibraryRole::arraySpliceCopy);
        if (!callee.has_value()) return;
        const auto value = lowerExpression(expression);
        if (!value.has_value() || currentBlockTerminated()) return;
        auto call = makeInstruction(ir::Opcode::call, expression->span);
        call.callee = *callee;
        call.operands = { target.slot.id, value->id };
        emit(std::move(call));
        return;
    }
}

} // namespace joyeer::lowering::detail
