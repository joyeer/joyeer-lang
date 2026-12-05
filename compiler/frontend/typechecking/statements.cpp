#include "builder.h"

#include "compiler/frontend/intrinsics.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <unordered_map>

namespace joyeer::typing {

bool TypeCheckingBuilder::requireAssignable(TypeId source, TypeId destination, SourceSpan span) {
    if (model->typeContext.isAssignable(source, destination)) return true;
    report(
            TypeCheckingDiagnosticId::typeMismatch,
            span,
            "cannot use value of type '" + model->typeContext.displayName(source) +
                    "' where '" + model->typeContext.displayName(destination) +
                "' is required",
            "expected '" + model->typeContext.displayName(destination) +
                "' but found '" + model->typeContext.displayName(source) + "'");
    return false;
}

std::optional<TypeId> TypeCheckingBuilder::declaredAnnotationType(
        const syntax::BindingDeclSyntax::Ptr& declaration) {
    if (declaration->annotation == nullptr) return std::nullopt;
    const auto symbol = model->semanticModelValue->declaredSymbol(declaration);
    if (symbol.has_value()) {
        const auto found = model->symbolTypes.find(*symbol);
        if (found != model->symbolTypes.end()) return found->second;
    }
    return resolveType(declaration->annotation);
}

void TypeCheckingBuilder::checkBinding(const syntax::BindingDeclSyntax::Ptr& declaration) {
    const auto annotation = declaredAnnotationType(declaration);
    std::optional<TypeId> initializer;
    if (declaration->initializer != nullptr) {
        permitMove(declaration->initializer);
        initializer = checkExpression(declaration->initializer, annotation);
        requireNoImplicitCopy(declaration->initializer, initializer);
    }

    TypeId bindingType = model->typeContext.errorType();
    if (annotation.has_value()) {
        bindingType = *annotation;
        if (initializer.has_value()) {
            requireAssignable(*initializer, bindingType, declaration->initializer->span);
        }
    } else if (initializer.has_value()) {
        bindingType = *initializer;
    } else {
        report(
                TypeCheckingDiagnosticId::missingContextualType,
                declaration->span,
                "binding requires a type annotation or an initializer");
    }

    // A `Never` binding with no initializer could never be given a value.
    if (declaration->initializer == nullptr && bindingType == model->typeContext.neverType()) {
        report(TypeCheckingDiagnosticId::invalidTypeArgument, declaration->span,
               "a binding cannot have the type 'Never': it has no values",
               "'Never' is only the result type of a function that does not return (spec 2.9)");
    }

    // The parser rewrites `for x in source` into a hidden `$for<N>` copy of the
    // source that is later counted and subscripted. Reject a source that cannot
    // be, and poison the binding so the rewrite adds no follow-on errors.
    if (isForInSourceBinding(declaration) && initializer.has_value() &&
        *initializer != model->typeContext.errorType()) {
        const auto* sourceType = model->typeContext.type(*initializer);
        if (sourceType == nullptr || (!model->isArrayRoleType(*initializer) &&
                                      sourceType->kind != TypeKind::string)) {
            report(
                    TypeCheckingDiagnosticId::notIterable,
                    declaration->initializer->span,
                    "cannot iterate over a value of type '" +
                            model->typeContext.displayName(*initializer) +
                            "'; 'for' needs an array, a string, or an integer range "
                            "('a..<b' or 'a...b')");
            bindingType = model->typeContext.errorType();
        }
    }

    // Iterating an array of linear elements would drop them; there is no consuming iteration.
    if (isForInSourceBinding(declaration) && bindingType != model->typeContext.errorType()) {
        const auto* sourceType = model->typeContext.type(bindingType);
        if (sourceType != nullptr && model->isArrayRoleType(bindingType) &&
            sourceType->arguments.size() == 1 && model->isLinear(sourceType->arguments[0])) {
            report(TypeCheckingDiagnosticId::linearCollectionElement,
                   declaration->initializer == nullptr ? declaration->span
                                                       : declaration->initializer->span,
                   "cannot iterate over an array of linear elements",
                   "drain it with removeLast instead");
        }
    }
    if (bindingType != model->typeContext.errorType()) {
        requireNoLinearDictionary(bindingType, declaration->span);
    }

    const auto symbol = model->semanticModelValue->declaredSymbol(declaration);
    if (symbol.has_value()) model->symbolTypes[*symbol] = bindingType;
    recordNodeType(declaration, bindingType);
}

// `$for<N>`: the hidden source copy made by the parser's for-in rewrite
// (`$for<N>i` and the range temporaries carry a suffix after the digits).
bool TypeCheckingBuilder::isForInSourceBinding(const syntax::BindingDeclSyntax::Ptr& declaration) {
    if (declaration->name == nullptr) return false;
    const auto& name = declaration->name->rawValue;
    if (name.size() <= 4 || name.compare(0, 4, "$for") != 0) return false;
    return std::all_of(name.begin() + 4, name.end(),
            [](unsigned char c) { return std::isdigit(c) != 0; });
}

// The type-level rules of linear types (decision 0015): the `linear` modifier is for
// toolchain-authorized sources, and a linear value has no `deinit` to run, so a type with a
// `deinit` may not be or hold one.
void TypeCheckingBuilder::checkLinearStructure(const syntax::StructDeclSyntax::Ptr& structure) {
    if (structure->isLinear &&
        !model->semanticModelValue->isRuntimeSource(structure->span) &&
        !model->semanticModelValue->isCoreSource(structure->span)) {
        report(TypeCheckingDiagnosticId::linearReserved, structure->linearSpan,
               "'linear' is reserved for toolchain-authorized sources");
    }
    if (structure->isLinear && structure->fields.empty()) {
        report(TypeCheckingDiagnosticId::linearStructWithoutFields, structure->span,
               "a linear struct needs at least one field: it ends by consuming its fields",
               "add a field, or use a different design");
    }
    for (const auto& field : structure->fields) {
        const auto fieldSymbol = model->semanticModelValue->declaredSymbol(field);
        const auto fieldType = fieldSymbol.has_value() ? model->typeOf(*fieldSymbol)
                                                       : std::optional<TypeId>();
        if (fieldType.has_value()) requireNoLinearDictionary(*fieldType, field->span);
    }
    if (structure->deinitializer == nullptr) return;
    const auto symbol = model->semanticModelValue->declaredSymbol(structure);
    const auto type = symbol.has_value() ? model->typeOf(*symbol) : std::optional<TypeId>();
    if (type.has_value() && model->isLinear(*type) && !model->isArrayRoleType(*type) &&
        !(symbol.has_value() && model->semanticModelValue->symbol(*symbol)->libraryRole ==
                semantic::LibraryRole::arrayType)) {
        report(TypeCheckingDiagnosticId::linearInDeinitType, structure->deinitializer->span,
               "a linear value is never destroyed implicitly, so '" +
                       (structure->name == nullptr ? std::string() : structure->name->rawValue) +
                       "' cannot declare 'deinit'",
               "remove the 'deinit', or end the linear field explicitly instead");
    }
}

// A Dict cannot hold a linear key or value: nothing could drain it.
void TypeCheckingBuilder::requireNoLinearDictionary(TypeId id, SourceSpan span) {
    const auto* type = model->typeContext.type(id);
    if (type == nullptr) return;
    const auto arguments = type->arguments;
    if (model->typeContext.isDictionary(type) &&
        std::any_of(arguments.begin(), arguments.end(),
                    [this](TypeId argument) { return model->isLinear(argument); })) {
        report(TypeCheckingDiagnosticId::linearCollectionElement, span,
               "a dictionary cannot hold a linear key or value ('" +
                       model->typeContext.displayName(id) + "')",
               "use an array and drain it with removeLast");
        return;
    }
    for (const auto argument : arguments) requireNoLinearDictionary(argument, span);
}

void TypeCheckingBuilder::checkTopLevelBody(const syntax::NodePtr& node) {
    if (node == nullptr) return;
    switch (node->kind) {
        case syntax::Kind::bindingDecl: {
            const auto binding = std::static_pointer_cast<syntax::BindingDeclSyntax>(node);
            checkBinding(binding);
            // Nothing would ever end a top-level linear constant.
            const auto symbol = model->semanticModelValue->declaredSymbol(binding);
            const auto type = symbol.has_value() ? model->typeOf(*symbol) : std::optional<TypeId>();
            if (type.has_value() && model->isLinear(*type)) {
                report(TypeCheckingDiagnosticId::linearTopLevelBinding, binding->span,
                       "a top-level constant cannot have the linear type '" +
                               model->typeContext.displayName(*type) + "'",
                       "declare it inside a function, where it can be ended");
            }
            break;
        }
        case syntax::Kind::functionDecl:
            checkFunctionBody(std::static_pointer_cast<syntax::FunctionDeclSyntax>(node));
            break;
        case syntax::Kind::enumDecl: {
            const auto enumeration = std::static_pointer_cast<syntax::EnumDeclSyntax>(node);
            const auto enumSym = model->semanticModelValue->declaredSymbol(enumeration);
            const auto prevSelfOwner = selfOwner;
            const auto prevSelfArgs = selfArguments;
            if (enumSym.has_value()) {
                selfOwner = enumSym;
                selfArguments.clear();
                if (const auto* params = model->genericParameters(*enumSym)) {
                    for (const auto p : *params) selfArguments.push_back(model->typeContext.typeParameterType(p));
                }
            }
            for (const auto& method : enumeration->methods) checkFunctionBody(method);
            selfOwner = prevSelfOwner;
            selfArguments = prevSelfArgs;
            break;
        }
        case syntax::Kind::extensionDecl: {
            const auto extension = std::static_pointer_cast<syntax::ExtensionDeclSyntax>(node);
            const auto prevSelfOwner = selfOwner;
            const auto prevSelfArgs = selfArguments;
            enterExtension(extension);
            for (const auto& method : extension->methods) checkFunctionBody(method);
            selfOwner = prevSelfOwner;
            selfArguments = prevSelfArgs;
            break;
        }
        case syntax::Kind::structDecl: {
            const auto structure = std::static_pointer_cast<syntax::StructDeclSyntax>(node);
            checkLinearStructure(structure);
            const auto structSymbol = model->semanticModelValue->declaredSymbol(structure);
            const auto prevSelfOwner = selfOwner;
            const auto prevSelfArgs = selfArguments;
            if (structSymbol.has_value()) {
                selfOwner = structSymbol;
                selfArguments.clear();
                if (const auto* params = model->genericParameters(*structSymbol)) {
                    for (const auto p : *params) selfArguments.push_back(model->typeContext.typeParameterType(p));
                }
            }
            for (const auto& method : structure->methods) checkFunctionBody(method);
            if (structure->deinitializer != nullptr) {
                insideDeinit = true;
                checkFunctionBody(structure->deinitializer);
                insideDeinit = false;
            }
            auto effectiveStructVis = structure->visibility;
            for (const auto& field : structure->fields) {
                if (static_cast<int>(field->visibility) < static_cast<int>(effectiveStructVis)) {
                    effectiveStructVis = field->visibility;
                }
            }
            const auto previousReturn = currentReturnType;
            const auto previousLoop = loopDepth;
            const auto previousFunction = currentFunction;
            const auto previousInDefault = inDefaultExpression;
            currentReturnType = std::nullopt;
            loopDepth = 0;
            currentFunction = structSymbol;
            inDefaultExpression = true;
            for (const auto& field : structure->fields) {
                if (field->initializer == nullptr) continue;
                const auto symbol = model->semanticModelValue->declaredSymbol(field);
                const auto expected = symbol.has_value()
                        ? model->typeOf(*symbol)
                        : std::optional<TypeId>();
                const auto actual = checkExpression(field->initializer, expected);
                if (expected.has_value() && actual.has_value()) {
                    requireAssignable(*actual, *expected, field->initializer->span);
                    if (*actual != model->typeContext.neverType()) {
                        requireNoImplicitCopy(field->initializer, actual);
                    }
                }
                if (structSymbol.has_value() &&
                    !model->semanticModelValue->isPreludeSource(structure->span)) {
                    checkDefaultExpressionAccessibility(
                            field->initializer,
                            effectiveStructVis,
                            "struct '" + symbolName(*structSymbol) + "'");
                }
            }
            inDefaultExpression = previousInDefault;
            currentFunction = previousFunction;
            currentReturnType = previousReturn;
            loopDepth = previousLoop;
            selfOwner = prevSelfOwner;
            selfArguments = prevSelfArgs;
            break;
        }
        default:
            break;
    }
}

namespace {

int visibilityRank(syntax::Visibility visibility) {
    switch (visibility) {
        case syntax::Visibility::private_: return 0;
        case syntax::Visibility::internal: return 1;
        case syntax::Visibility::public_: return 2;
    }
    return 1;
}

const char* visibilityWord(syntax::Visibility visibility) {
    switch (visibility) {
        case syntax::Visibility::private_: return "private";
        case syntax::Visibility::internal: return "internal";
        case syntax::Visibility::public_: return "public";
    }
    return "internal";
}

syntax::Visibility minVisibility(syntax::Visibility left, syntax::Visibility right) {
    return visibilityRank(left) <= visibilityRank(right) ? left : right;
}

template<typename Visitor>
void walkExprTree(const syntax::NodePtr& node, Visitor&& visit) {
    if (node == nullptr) return;
    visit(node);
    switch (node->kind) {
        case syntax::Kind::nominalType:
            for (const auto& arg : std::static_pointer_cast<syntax::NominalTypeSyntax>(node)->arguments) {
                walkExprTree(arg, visit);
            }
            break;
        case syntax::Kind::arrayType:
            walkExprTree(std::static_pointer_cast<syntax::ArrayTypeSyntax>(node)->element, visit);
            break;
        case syntax::Kind::dictionaryType: {
            const auto dict = std::static_pointer_cast<syntax::DictionaryTypeSyntax>(node);
            walkExprTree(dict->key, visit);
            walkExprTree(dict->value, visit);
            break;
        }
        case syntax::Kind::optionalType:
            walkExprTree(std::static_pointer_cast<syntax::OptionalTypeSyntax>(node)->wrapped, visit);
            break;
        case syntax::Kind::functionType: {
            const auto fn = std::static_pointer_cast<syntax::FunctionTypeSyntax>(node);
            for (const auto& param : fn->parameters) walkExprTree(param.type, visit);
            walkExprTree(fn->result, visit);
            break;
        }
        case syntax::Kind::enumCasePattern: {
            const auto pat = std::static_pointer_cast<syntax::EnumCasePatternSyntax>(node);
            for (const auto& arg : pat->arguments) {
                if (arg != nullptr) walkExprTree(arg->pattern, visit);
            }
            break;
        }
        case syntax::Kind::parenthesizedExpr:
            walkExprTree(std::static_pointer_cast<syntax::ParenthesizedExprSyntax>(node)->expression, visit);
            break;
        case syntax::Kind::prefixExpr: {
            const auto prefix = std::static_pointer_cast<syntax::PrefixExprSyntax>(node);
            walkExprTree(prefix->operand, visit);
            walkExprTree(prefix->castTarget, visit);
            break;
        }
        case syntax::Kind::accessExpr:
            walkExprTree(std::static_pointer_cast<syntax::AccessExprSyntax>(node)->operand, visit);
            break;
        case syntax::Kind::propagateExpr:
            walkExprTree(std::static_pointer_cast<syntax::PropagateExprSyntax>(node)->operand, visit);
            break;
        case syntax::Kind::binaryExpr: {
            const auto bin = std::static_pointer_cast<syntax::BinaryExprSyntax>(node);
            walkExprTree(bin->left, visit);
            walkExprTree(bin->right, visit);
            break;
        }
        case syntax::Kind::assignmentExpr: {
            const auto assign = std::static_pointer_cast<syntax::AssignmentExprSyntax>(node);
            walkExprTree(assign->target, visit);
            walkExprTree(assign->value, visit);
            break;
        }
        case syntax::Kind::memberExpr:
            walkExprTree(std::static_pointer_cast<syntax::MemberExprSyntax>(node)->base, visit);
            break;
        case syntax::Kind::contextualCaseExpr: {
            const auto ccase = std::static_pointer_cast<syntax::ContextualCaseExprSyntax>(node);
            for (const auto& arg : ccase->arguments) {
                if (arg != nullptr) walkExprTree(arg->value, visit);
            }
            break;
        }
        case syntax::Kind::callExpr: {
            const auto call = std::static_pointer_cast<syntax::CallExprSyntax>(node);
            walkExprTree(call->callee, visit);
            for (const auto& arg : call->arguments) {
                if (arg != nullptr) walkExprTree(arg->value, visit);
            }
            if (call->trailingBlock != nullptr) walkExprTree(call->trailingBlock, visit);
            break;
        }
        case syntax::Kind::subscriptExpr: {
            const auto sub = std::static_pointer_cast<syntax::SubscriptExprSyntax>(node);
            walkExprTree(sub->base, visit);
            walkExprTree(sub->index, visit);
            break;
        }
        case syntax::Kind::arrayExpr:
            for (const auto& el : std::static_pointer_cast<syntax::ArrayExprSyntax>(node)->elements) {
                walkExprTree(el, visit);
            }
            break;
        case syntax::Kind::stringInterpolationExpr:
            for (const auto& part : std::static_pointer_cast<syntax::StringInterpolationExprSyntax>(node)->expressions) {
                walkExprTree(part, visit);
            }
            break;
        case syntax::Kind::dictionaryExpr:
            for (const auto& entry : std::static_pointer_cast<syntax::DictionaryExprSyntax>(node)->entries) {
                if (entry != nullptr) {
                    walkExprTree(entry->key, visit);
                    walkExprTree(entry->value, visit);
                }
            }
            break;
        case syntax::Kind::blockExpr:
            for (const auto& item : std::static_pointer_cast<syntax::BlockExprSyntax>(node)->items) {
                walkExprTree(item, visit);
            }
            break;
        case syntax::Kind::bindingDecl: {
            const auto binding = std::static_pointer_cast<syntax::BindingDeclSyntax>(node);
            walkExprTree(binding->annotation, visit);
            walkExprTree(binding->initializer, visit);
            break;
        }
        case syntax::Kind::ifExpr: {
            const auto conditional = std::static_pointer_cast<syntax::IfExprSyntax>(node);
            walkExprTree(conditional->condition, visit);
            walkExprTree(conditional->thenBranch, visit);
            walkExprTree(conditional->elseBranch, visit);
            break;
        }
        case syntax::Kind::matchExpr: {
            const auto matched = std::static_pointer_cast<syntax::MatchExprSyntax>(node);
            walkExprTree(matched->scrutinee, visit);
            for (const auto& arm : matched->arms) {
                if (arm != nullptr) {
                    walkExprTree(arm->pattern, visit);
                    walkExprTree(arm->body, visit);
                }
            }
            break;
        }
        case syntax::Kind::whileStmt: {
            const auto loop = std::static_pointer_cast<syntax::WhileStmtSyntax>(node);
            walkExprTree(loop->condition, visit);
            walkExprTree(loop->body, visit);
            break;
        }
        case syntax::Kind::returnExpr:
            walkExprTree(std::static_pointer_cast<syntax::ReturnExprSyntax>(node)->value, visit);
            break;
        default:
            break;
    }
}

} // namespace

void TypeCheckingBuilder::checkDefaultExpressionAccessibility(
        const syntax::ExprPtr& expression,
        syntax::Visibility effectiveVisibility,
        const std::string& ownerDescription) {
    if (expression == nullptr) return;
    if (effectiveVisibility == syntax::Visibility::private_) return;
    const auto checkSymbol = [&](semantic::SymbolId id, SourceSpan span) {
        const auto* target = symbolOf(id);
        if (target == nullptr) return;
        // Builtins, prelude symbols, type parameters, and local bindings inside the default are always allowed.
        if (target->kind == semantic::SymbolKind::builtinType ||
            target->kind == semantic::SymbolKind::builtinFunction ||
            target->kind == semantic::SymbolKind::builtinMember ||
            target->kind == semantic::SymbolKind::builtinEnumCase ||
            target->kind == semantic::SymbolKind::typeParameter ||
            target->kind == semantic::SymbolKind::patternBinding ||
            target->kind == semantic::SymbolKind::parameter ||
            model->semanticModelValue->isPreludeSource(target->span)) {
            if (effectiveVisibility == syntax::Visibility::public_ &&
                target->kind == semantic::SymbolKind::builtinFunction &&
                intrinsic::isLayoutIntrinsic(target->name)) {
                report(TypeCheckingDiagnosticId::inaccessibleDefaultExpression, span,
                       "default expression of public " + ownerDescription +
                               " cannot directly call layout intrinsic '" + target->name + "'",
                       "wrap the intrinsic in a public helper function instead");
            }
            return;
        }
        const auto* ownerScope = model->semanticModelValue->scope(target->ownerScope);
        if (ownerScope != nullptr &&
            (ownerScope->kind == semantic::ScopeKind::block ||
             ownerScope->kind == semantic::ScopeKind::matchArm ||
             ownerScope->kind == semantic::ScopeKind::function)) {
            return;
        }
        if (effectiveVisibility == syntax::Visibility::public_) {
            const auto* binding = model->nativeBinding(id);
            if (binding != nullptr && binding->kind == NativeBindingKind::cImport) {
                report(TypeCheckingDiagnosticId::inaccessibleDefaultExpression, span,
                       "default expression of public " + ownerDescription +
                               " cannot directly call native binding '" + target->name + "'",
                       "wrap the native binding in a public Joyeer helper function instead");
                return;
            }
        }
        auto targetVis = target->visibility;
        if (target->containingSymbol.has_value()) {
            if (const auto* owner = symbolOf(*target->containingSymbol)) {
                targetVis = minVisibility(targetVis, owner->visibility);
            }
        }
        if (visibilityRank(targetVis) < visibilityRank(effectiveVisibility)) {
            report(TypeCheckingDiagnosticId::inaccessibleDefaultExpression, span,
                   std::string("default expression of ") + visibilityWord(effectiveVisibility) +
                           " " + ownerDescription + " cannot reference " +
                           visibilityWord(targetVis) + " declaration '" + target->name + "'",
                   "make '" + target->name + "' at least " + visibilityWord(effectiveVisibility) +
                           " or reduce the visibility of " + ownerDescription);
        }
    };

    std::unordered_set<const syntax::Node*> skipCalleeNodes;
    walkExprTree(expression, [&](const syntax::NodePtr& node) {
        if (node->kind == syntax::Kind::callExpr) {
            const auto call = std::static_pointer_cast<syntax::CallExprSyntax>(node);
            if (const auto target = model->callTarget(node)) {
                checkSymbol(*target, node->span);
                if (call->callee != nullptr) skipCalleeNodes.insert(call->callee.get());
                return;
            }
        }
        if (skipCalleeNodes.contains(node.get())) return;
        if (const auto ref = model->referencedSymbol(node)) {
            checkSymbol(*ref, node->span);
        }
    });
}

void TypeCheckingBuilder::checkParameterDefaults(
        const syntax::FunctionDeclSyntax::Ptr& function,
        semantic::SymbolId functionSymbol,
        const TypedCallableSignature* signature) {
    const auto* symbol = symbolOf(functionSymbol);
    if (symbol == nullptr || signature == nullptr) return;
    const bool hasAnyDefaultOrCollect = std::any_of(
            function->parameters.begin(),
            function->parameters.end(),
            [](const auto& parameter) {
                return parameter != nullptr && (parameter->defaultValue != nullptr || parameter->isCollect);
            });
    if (!hasAnyDefaultOrCollect) return;

    const bool hasNativeAttr = std::any_of(
            function->attributes.begin(),
            function->attributes.end(),
            [](const syntax::AttributeSyntax& attr) {
                return attr.name != nullptr &&
                        (attr.name->rawValue == "c_extern" || attr.name->rawValue == "c_export");
            });
    const bool isNative = model->nativeBinding(functionSymbol) != nullptr || hasNativeAttr;
    const bool isRootMain = !function->isMethod() &&
            !model->semanticModelValue->isPreludeSource(function->span) &&
            model->semanticModelValue->moduleOf(function->span) == 0 &&
            symbol->name == "main";

    auto effectiveVis = symbol->visibility;
    if (symbol->containingSymbol.has_value()) {
        if (const auto* owner = symbolOf(*symbol->containingSymbol)) {
            effectiveVis = minVisibility(effectiveVis, owner->visibility);
        }
    }

    const auto previousReturnType = currentReturnType;
    const auto previousLoopDepth = loopDepth;
    const auto previousFunction = currentFunction;
    const auto previousInDefault = inDefaultExpression;
    currentReturnType = std::nullopt;
    loopDepth = 0;
    currentFunction = functionSymbol;
    inDefaultExpression = true;

    size_t writtenCount = 0;
    for (const auto& parameter : function->parameters) {
        if (parameter != nullptr && !parameter->isReceiver) ++writtenCount;
    }

    size_t paramIdx = 0;
    for (const auto& parameter : function->parameters) {
        if (parameter == nullptr || parameter->isReceiver) continue;
        const auto currentIdx = paramIdx++;
        const auto effect = parameter->accessEffect();
        const auto paramType = currentIdx < signature->parameters.size()
                ? signature->parameters[currentIdx]
                : model->typeContext.errorType();

        if (parameter->isCollect) {
            const auto collectSpan = parameter->collectToken != nullptr
                    ? parameter->collectToken->span
                    : parameter->span;
            if (currentIdx + 1 != writtenCount) {
                report(TypeCheckingDiagnosticId::invalidCollectParameter,
                       collectSpan,
                       "'@collect' is allowed only on the final parameter (spec 3.2.8)",
                       "move the '@collect' parameter to the end of the parameter list");
            } else if (isNative) {
                report(TypeCheckingDiagnosticId::invalidCollectParameter,
                       collectSpan,
                       "native C binding '" + symbol->name + "' cannot declare '@collect' parameters (spec 19.2)",
                       "remove '@collect' or wrap the C binding in an ordinary Joyeer function");
            } else if (isRootMain) {
                report(TypeCheckingDiagnosticId::invalidCollectParameter,
                       collectSpan,
                       "entry point 'main' cannot declare '@collect' parameters (spec 3.2.6)",
                       "remove '@collect' from 'main'");
            } else if (effect == syntax::AccessEffect::inout || effect == syntax::AccessEffect::initializing) {
                report(TypeCheckingDiagnosticId::invalidCollectParameter,
                       collectSpan,
                       "a '@collect' parameter must be 'borrowing' or 'consuming', not '" +
                               std::string(effect == syntax::AccessEffect::inout ? "inout" : "initializing") + "'",
                       "declare the '@collect' parameter 'borrowing' (the default) or 'consuming'");
            } else if (paramType != model->typeContext.errorType()) {
                const auto* record = model->typeContext.type(paramType);
                if (!model->typeContext.isArray(record) || record->arguments.size() != 1) {
                    report(TypeCheckingDiagnosticId::invalidCollectParameter,
                           collectSpan,
                           "a '@collect' parameter must have array type '[T]', found '" +
                                   model->typeContext.displayName(paramType) + "'",
                           "change the parameter type to '[T]' or remove '@collect'");
                } else {
                    const auto elemType = record->arguments[0];
                    if (model->isLinear(elemType)) {
                        report(TypeCheckingDiagnosticId::invalidCollectParameter,
                               collectSpan,
                               "a '@collect' parameter cannot collect linear element type '" +
                                       model->typeContext.displayName(elemType) + "' (spec 3.2.8)",
                               "pass linear values explicitly in an array argument instead");
                    } else if (elemType == model->typeContext.voidType() ||
                               elemType == model->typeContext.neverType()) {
                        report(TypeCheckingDiagnosticId::invalidCollectParameter,
                               collectSpan,
                               "a '@collect' parameter cannot collect element type '" +
                                       model->typeContext.displayName(elemType) + "' (spec 3.2.8)",
                               "use a non-Void element type or pass '[Void]' explicitly by label");
                    }
                }
            }
        }

        if (parameter->defaultValue == nullptr) continue;

        if (isNative) {
            report(TypeCheckingDiagnosticId::invalidDefaultParameter,
                   parameter->defaultValue->span,
                   "native C binding '" + symbol->name + "' cannot declare default parameter values (spec 19.2)",
                   "remove the default value, or wrap the binding in an ordinary Joyeer function");
        } else if (isRootMain) {
            report(TypeCheckingDiagnosticId::invalidDefaultParameter,
                   parameter->defaultValue->span,
                   "entry point 'main' cannot declare default parameter values (spec 3.2.6)",
                   "remove the default value from 'main'");
        }

        if (effect == syntax::AccessEffect::inout || effect == syntax::AccessEffect::initializing) {
            report(TypeCheckingDiagnosticId::invalidDefaultParameter,
                   parameter->defaultValue->span,
                   "an '" + std::string(effect == syntax::AccessEffect::inout ? "inout" : "initializing") +
                           "' parameter cannot have a default value",
                   "only 'borrowing' and 'consuming' parameters may declare defaults (spec 3.2.5)");
        } else if (effect == syntax::AccessEffect::borrowing && model->isLinear(paramType)) {
            report(TypeCheckingDiagnosticId::invalidDefaultParameter,
                   parameter->defaultValue->span,
                   "a 'borrowing' parameter of linear type '" +
                           model->typeContext.displayName(paramType) + "' cannot have a default value",
                   "declare the parameter 'consuming' or remove the default value (spec 3.2.5)");
        }

        auto unwrappedDefault = parameter->defaultValue;
        while (unwrappedDefault != nullptr && unwrappedDefault->kind == syntax::Kind::parenthesizedExpr) {
            unwrappedDefault = std::static_pointer_cast<syntax::ParenthesizedExprSyntax>(unwrappedDefault)->expression;
        }
        if (unwrappedDefault != nullptr && unwrappedDefault->kind == syntax::Kind::accessExpr) {
            const auto access = std::static_pointer_cast<syntax::AccessExprSyntax>(unwrappedDefault);
            if (access->marker != nullptr && access->marker->kind == kwConsume) {
                report(TypeCheckingDiagnosticId::invalidDefaultParameter,
                       unwrappedDefault->span,
                       "do not write 'consume' in a default parameter expression",
                       "write the expression directly without 'consume' (spec 3.2.5)");
                permitMove(unwrappedDefault);
            }
        }

        const auto actual = checkExpression(parameter->defaultValue, paramType);
        if (actual.has_value() && paramType != model->typeContext.errorType()) {
            requireAssignable(*actual, paramType, parameter->defaultValue->span);
            if (*actual != model->typeContext.neverType()) {
                requireNoImplicitCopy(parameter->defaultValue, actual);
            }
        }
        if (!model->semanticModelValue->isPreludeSource(function->span)) {
            checkDefaultExpressionAccessibility(
                    parameter->defaultValue,
                    effectiveVis,
                    (function->isMethod() ? "method '" : "function '") + symbol->name + "'");
        }
    }

    inDefaultExpression = previousInDefault;
    currentReturnType = previousReturnType;
    loopDepth = previousLoopDepth;
    currentFunction = previousFunction;
}

void TypeCheckingBuilder::checkDefaultParameterCycles(const syntax::SourceFileSyntax::Ptr& root) {
    if (root == nullptr) return;
    struct NodeInfo {
        SourceSpan span;
        std::string label;
        std::vector<uint64_t> edges;
    };
    const auto makeKey = [](semantic::SymbolId callable, size_t index) -> uint64_t {
        return (static_cast<uint64_t>(callable) << 32) | static_cast<uint64_t>(index);
    };
    std::unordered_map<uint64_t, NodeInfo> graph;
    std::vector<uint64_t> order;

    const auto collectForExpr = [&](uint64_t fromKey, const syntax::ExprPtr& expr,
                                    SourceSpan span, std::string label) {
        NodeInfo info { span, std::move(label), {} };
        walkExprTree(expr, [&](const syntax::NodePtr& node) {
            if (node->kind != syntax::Kind::callExpr) return;
            const auto call = std::static_pointer_cast<syntax::CallExprSyntax>(node);
            const auto target = model->callTarget(call);
            if (!target.has_value()) return;
            const auto* callee = symbolOf(*target);
            if (callee == nullptr || !callee->callable.has_value()) return;
            const auto& params = callee->callable->parameters;
            std::vector<bool> supplied(params.size(), false);
            for (size_t argIdx = 0; argIdx < call->arguments.size(); ++argIdx) {
                if (const auto paramIdx = parameterIndexForArgument(*callee, *call->arguments[argIdx], argIdx)) {
                    if (*paramIdx < supplied.size()) supplied[*paramIdx] = true;
                }
            }
            if (call->trailingBlock != nullptr && !params.empty() && params.back().isCollect) {
                supplied.back() = true;
            }
            for (size_t paramIdx = 0; paramIdx < params.size(); ++paramIdx) {
                if (!params[paramIdx].required && !supplied[paramIdx]) {
                    info.edges.push_back(makeKey(*target, paramIdx));
                }
            }
        });
        graph.emplace(fromKey, std::move(info));
        order.push_back(fromKey);
    };

    const auto collectFunction = [&](const syntax::FunctionDeclSyntax::Ptr& fn) {
        if (fn == nullptr) return;
        const auto sym = model->semanticModelValue->declaredSymbol(fn);
        if (!sym.has_value()) return;
        size_t paramIdx = 0;
        for (const auto& param : fn->parameters) {
            if (param == nullptr || param->isReceiver) continue;
            const auto idx = paramIdx++;
            if (param->defaultValue == nullptr) continue;
            const auto pName = param->name != nullptr ? param->name->rawValue : std::to_string(idx);
            collectForExpr(makeKey(*sym, idx), param->defaultValue, param->defaultValue->span,
                    symbolName(*sym) + "." + pName);
        }
    };

    for (const auto& item : root->items) {
        if (item == nullptr) continue;
        switch (item->kind) {
            case syntax::Kind::functionDecl:
                collectFunction(std::static_pointer_cast<syntax::FunctionDeclSyntax>(item));
                break;
            case syntax::Kind::structDecl: {
                const auto structure = std::static_pointer_cast<syntax::StructDeclSyntax>(item);
                for (const auto& method : structure->methods) collectFunction(method);
                const auto structSym = model->semanticModelValue->declaredSymbol(structure);
                const auto* structRec = structSym.has_value() ? symbolOf(*structSym) : nullptr;
                if (structRec != nullptr && structRec->synthesizedInitializer.has_value()) {
                    const auto initSym = *structRec->synthesizedInitializer;
                    for (size_t fIdx = 0; fIdx < structure->fields.size(); ++fIdx) {
                        const auto& field = structure->fields[fIdx];
                        if (field == nullptr || field->initializer == nullptr) continue;
                        const auto fName = field->name != nullptr ? field->name->rawValue : std::to_string(fIdx);
                        collectForExpr(makeKey(initSym, fIdx), field->initializer, field->initializer->span,
                                structRec->name + "." + fName);
                    }
                }
                break;
            }
            case syntax::Kind::enumDecl:
                for (const auto& method : std::static_pointer_cast<syntax::EnumDeclSyntax>(item)->methods) {
                    collectFunction(method);
                }
                break;
            case syntax::Kind::extensionDecl:
                for (const auto& method : std::static_pointer_cast<syntax::ExtensionDeclSyntax>(item)->methods) {
                    collectFunction(method);
                }
                break;
            default:
                break;
        }
    }

    // 0 = unvisited, 1 = visiting, 2 = done
    std::unordered_map<uint64_t, uint8_t> color;
    std::unordered_set<uint64_t> reported;
    std::function<void(uint64_t)> dfs = [&](uint64_t u) {
        color[u] = 1;
        const auto it = graph.find(u);
        if (it != graph.end()) {
            for (const auto v : it->second.edges) {
                const auto c = color[v];
                if (c == 1) {
                    if (reported.insert(u).second) {
                        report(TypeCheckingDiagnosticId::cyclicDefaultParameter,
                               it->second.span,
                               "default value for '" + it->second.label +
                                       "' forms a cycle of omitted default arguments (spec 3.2.5)",
                               "pass the parameter explicitly in the default expression to break the cycle");
                    }
                } else if (c == 0 && graph.contains(v)) {
                    dfs(v);
                }
            }
        }
        color[u] = 2;
    };

    for (const auto key : order) {
        if (color[key] == 0) dfs(key);
    }
}

void TypeCheckingBuilder::checkFunctionBody(const syntax::FunctionDeclSyntax::Ptr& function) {
    const auto functionSymbol = model->semanticModelValue->declaredSymbol(function);
    const auto* signature = functionSymbol.has_value()
        ? model->callable(*functionSymbol)
        : nullptr;
    if (signature != nullptr) {
        for (const auto parameter : signature->parameters) {
            requireNoLinearDictionary(parameter, function->span);
        }
        requireNoLinearDictionary(signature->result, function->span);
    }
    if (functionSymbol.has_value()) {
        checkParameterDefaults(function, *functionSymbol, signature);
    }
    const auto previousReturnType = currentReturnType;
    const auto previousLoopDepth = loopDepth;
    loopDepth = 0;
    const auto previousFunction = currentFunction;
    currentFunction = functionSymbol;
    currentReturnType = signature == nullptr
        ? model->typeContext.errorType()
        : signature->result;
    // A `Void` or `Never` body discards its trailing expression, as IR lowering does.
    const bool discardedBody = currentReturnType.has_value() &&
            (*currentReturnType == model->typeContext.voidType() ||
             *currentReturnType == model->typeContext.neverType());
    const auto expectedBody = !discardedBody && currentReturnType.has_value() &&
            *currentReturnType != model->typeContext.errorType()
            ? currentReturnType : std::nullopt;
    checkBlock(function->body, expectedBody, discardedBody);
    // A trailing expression is the function's value; one that names a noncopyable place copies it.
    if (function->body != nullptr && !function->body->items.empty() &&
        currentReturnType.has_value() &&
        *currentReturnType != model->typeContext.voidType() &&
        *currentReturnType != model->typeContext.neverType()) {
        const auto last = std::dynamic_pointer_cast<syntax::ExprSyntax>(function->body->items.back());
        if (last != nullptr) requireNoImplicitCopy(last, model->typeOf(last));
    }
    currentReturnType = previousReturnType;
    loopDepth = previousLoopDepth;
    currentFunction = previousFunction;
}

// Every item but the last is a statement whose value is discarded; the last is discarded too when
// the block's own value is (`discarded`).
TypeId TypeCheckingBuilder::checkBlock(const syntax::BlockExprSyntax::Ptr& block,
        std::optional<TypeId> expected,
        bool discarded) {
    if (block == nullptr) return model->typeContext.errorType();
    TypeId result = model->typeContext.voidType();
    for (size_t index = 0; index < block->items.size(); ++index) {
        const auto isLast = index + 1 == block->items.size();
        if (!isLast || discarded) markValueDiscarded(block->items[index]);
        const auto itemType = checkNode(block->items[index], (!discarded && isLast) ? expected : std::nullopt);
        if (result != model->typeContext.neverType()) result = itemType;
    }
    recordNodeType(block, result);
    return result;
}

TypeId TypeCheckingBuilder::checkNode(const syntax::NodePtr& node,
        std::optional<TypeId> expected) {
    if (node == nullptr) return model->typeContext.errorType();
    if (node->kind == syntax::Kind::bindingDecl) {
        checkBinding(std::static_pointer_cast<syntax::BindingDeclSyntax>(node));
        return model->typeContext.voidType();
    }
    if (node->kind == syntax::Kind::whileStmt) {
        const auto statement = std::static_pointer_cast<syntax::WhileStmtSyntax>(node);
        ++loopDepth;
        const auto condition = checkExpression(statement->condition).value_or(
                model->typeContext.errorType());
        requireAssignable(
                condition,
                model->typeContext.boolType(),
                statement->condition->span);
        checkBlock(statement->body, std::nullopt, true);
        --loopDepth;
        recordNodeType(node, model->typeContext.voidType());
        return model->typeContext.voidType();
    }
    if (node->kind == syntax::Kind::breakStmt ||
        node->kind == syntax::Kind::continueStmt) {
        if (loopDepth == 0) {
            report(
                    TypeCheckingDiagnosticId::invalidLoopControl,
                    node->span,
                    node->kind == syntax::Kind::breakStmt
                            ? "'break' requires an enclosing loop in the current function"
                            : "'continue' requires an enclosing loop in the current function");
        }
        recordNodeType(node, model->typeContext.neverType());
        return model->typeContext.neverType();
    }
    if (isExpressionKind(node->kind)) {
        return checkExpression(std::static_pointer_cast<syntax::ExprSyntax>(node), expected).value_or(
                model->typeContext.errorType());
    }
    return model->typeContext.errorType();
}

void TypeCheckingBuilder::suppressDeferredReferences(const syntax::NodePtr& node) {
    if (node == nullptr) return;
    walkExprTree(node, [&](const syntax::NodePtr& child) {
        if (child != nullptr) markDeferredReferenceHandled(child);
    });
}

bool TypeCheckingBuilder::isExpressionKind(syntax::Kind kind) const {
    switch (kind) {
        case syntax::Kind::errorExpr:
        case syntax::Kind::nameExpr:
        case syntax::Kind::literalExpr:
        case syntax::Kind::stringInterpolationExpr:
        case syntax::Kind::unitExpr:
        case syntax::Kind::parenthesizedExpr:
        case syntax::Kind::prefixExpr:
        case syntax::Kind::accessExpr:
        case syntax::Kind::propagateExpr:
        case syntax::Kind::binaryExpr:
        case syntax::Kind::assignmentExpr:
        case syntax::Kind::memberExpr:
        case syntax::Kind::callExpr:
        case syntax::Kind::subscriptExpr:
        case syntax::Kind::arrayExpr:
        case syntax::Kind::dictionaryExpr:
        case syntax::Kind::contextualCaseExpr:
        case syntax::Kind::blockExpr:
        case syntax::Kind::ifExpr:
        case syntax::Kind::returnExpr:
        case syntax::Kind::matchExpr:
            return true;
        default:
            return false;
    }
}

} // namespace joyeer::typing
