#include "parser.h"
#include "intrinsics.h"

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <utility>

namespace joyeer::parser {

namespace {

uint32_t spanEnd(SourceSpan span) {
    return span.offset + span.length;
}

SourceSpan coveringSpan(SourceSpan first, SourceSpan last) {
    const uint32_t end = std::max(spanEnd(first), spanEnd(last));
    return SourceSpan { first.offset, end - first.offset, first.sourceId };
}

bool isVisibility(TokenKind kind) {
    return kind == kwPublic || kind == kwInternal || kind == kwPrivate;
}

syntax::Visibility visibilityFor(TokenKind kind) {
    if (kind == kwPublic) return syntax::Visibility::public_;
    if (kind == kwPrivate) return syntax::Visibility::private_;
    return syntax::Visibility::internal;
}

std::string quotedToken(const Token::Ptr& token) {
    if (token == nullptr || token->kind == endOfFile) {
        return "end of file";
    }
    if (token->kind == stringInterpolationStart) {
        return "string interpolation";
    }
    if (token->kind == stringInterpolationMiddle || token->kind == stringInterpolationEnd) {
        return "')'";
    }
    return "'" + token->rawValue + "'";
}

std::optional<std::string> canonicalTokenSpelling(TokenKind kind) {
    switch (kind) {
        case leftCurly: return "{";
        case rightCurly: return "}";
        case leftParen: return "(";
        case rightParen: return ")";
        case leftSquare: return "[";
        case rightSquare: return "]";
        case colon: return ":";
        case comma: return ",";
        case dot: return ".";
        case fatArrow: return "=>";
        case question: return "?";
        case greater: return ">";
        default: return std::nullopt;
    }
}

bool isBracketCloser(TokenKind kind) {
    return kind == rightCurly || kind == rightParen || kind == rightSquare;
}

class DelimiterScope {
public:
    DelimiterScope(std::vector<TokenKind>& activeClosers, TokenKind closer)
        : activeClosers(activeClosers) {
        activeClosers.push_back(closer);
    }

    ~DelimiterScope() {
        activeClosers.pop_back();
    }

    DelimiterScope(const DelimiterScope&) = delete;
    DelimiterScope& operator=(const DelimiterScope&) = delete;

private:
    std::vector<TokenKind>& activeClosers;
};

class TrailingBlockScope {
public:
    TrailingBlockScope(bool& flag, bool value): flag(flag), saved(flag) {
        flag = value;
    }

    ~TrailingBlockScope() {
        flag = saved;
    }

    TrailingBlockScope(const TrailingBlockScope&) = delete;
    TrailingBlockScope& operator=(const TrailingBlockScope&) = delete;

private:
    bool& flag;
    bool saved;
};

} // namespace

const char* diagnosticName(DiagnosticId id) {
    switch (id) {
        case DiagnosticId::expectedDeclaration: return "parser.expected-declaration";
        case DiagnosticId::expectedIdentifier: return "parser.expected-identifier";
        case DiagnosticId::expectedType: return "parser.expected-type";
        case DiagnosticId::expectedExpression: return "parser.expected-expression";
        case DiagnosticId::expectedPattern: return "parser.expected-pattern";
        case DiagnosticId::expectedBlock: return "parser.expected-block";
        case DiagnosticId::expectedToken: return "parser.expected-token";
        case DiagnosticId::unexpectedToken: return "parser.unexpected-token";
        case DiagnosticId::missingComma: return "parser.missing-comma";
        case DiagnosticId::missingListElement: return "parser.missing-list-element";
        case DiagnosticId::invalidAssignmentTarget: return "parser.invalid-assignment-target";
        case DiagnosticId::chainedComparison: return "parser.chained-comparison";
        case DiagnosticId::sameLineItems: return "parser.same-line-items";
        case DiagnosticId::unexpectedEndOfFile: return "parser.unexpected-eof";
        case DiagnosticId::unsupportedSyntax: return "parser.unsupported-syntax";
        case DiagnosticId::invalidDeinit: return "parser.invalid-deinit";
        case DiagnosticId::labeledFunctionTypeParameter: return "parser.labeled-function-type-parameter";
        case DiagnosticId::missingFunctionTypeResult: return "parser.missing-function-type-result";
        case DiagnosticId::parenthesizedType: return "parser.parenthesized-type";
        case DiagnosticId::nestingTooDeep: return "parser.nesting-too-deep";
    }
    return "parser.unknown";
}

std::string dump(const std::vector<Diagnostic>& diagnostics) {
    std::ostringstream out;
    for (const auto& diagnostic : diagnostics) {
        out << diagnosticName(diagnostic.id)
            << '@' << diagnostic.span.offset << ':' << diagnostic.span.length
            << ' ' << diagnostic.message << '\n';
    }
    return out.str();
}

TokenCursor::TokenCursor(const std::vector<Token::Ptr>& tokens): tokens(tokens) {
    uint32_t offset = 0;
    uint32_t line = 0;
    uint32_t column = 0;
    if (!tokens.empty()) {
        const auto& last = tokens.back();
        offset = spanEnd(last->span);
        line = last->lineNumber;
        column = last->columnAt + last->span.length;
    }
    fallbackEof = std::make_shared<Token>(
            endOfFile,
            "",
            SourceSpan {offset, 0, tokens.empty() ? 0 : tokens.back()->span.sourceId},
            line,
            column,
            true);
}

const Token::Ptr& TokenCursor::peek(size_t offset) const {
    if (index >= tokens.size() || offset >= tokens.size() - index) {
        return fallbackEof;
    }
    return tokens[index + offset];
}

const Token::Ptr& TokenCursor::previous() const {
    if (index == 0 || tokens.empty()) {
        return fallbackEof;
    }
    return tokens[std::min(index, tokens.size()) - 1];
}

const Token::Ptr& TokenCursor::tokenAt(size_t position) const {
    if (position >= tokens.size()) {
        return fallbackEof;
    }
    return tokens[position];
}

bool TokenCursor::at(TokenKind kind, size_t offset) const {
    return peek(offset)->kind == kind;
}

Token::Ptr TokenCursor::eat(TokenKind kind) {
    if (!at(kind)) {
        return nullptr;
    }
    return advance();
}

Token::Ptr TokenCursor::advance() {
    const auto token = peek();
    if (!atEnd() && index < tokens.size()) {
        ++index;
    }
    return token;
}

bool TokenCursor::atEnd() const {
    return peek()->kind == endOfFile;
}

size_t TokenCursor::position() const {
    return index;
}

TokenCursor::Checkpoint TokenCursor::checkpoint() const {
    return index;
}

void TokenCursor::rewind(Checkpoint checkpoint) {
    index = std::min(checkpoint, tokens.size());
}

Parser::Parser(const std::vector<Token::Ptr>& tokens, bool intrinsicTypeArguments, bool preludeAnnotations):
        cursor(tokens), intrinsicTypeArguments(intrinsicTypeArguments), preludeAnnotations(preludeAnnotations) {
}

ParseResult Parser::parse() {
    const size_t start = cursor.position();
    std::vector<syntax::NodePtr> items;
    std::vector<syntax::ImportSyntax> imports;

    while (!cursor.atEnd()) {
        const size_t before = cursor.position();
        if (cursor.eat(kwImport) != nullptr) {
            if (!items.empty()) {
                report(DiagnosticId::unexpectedToken, spanFrom(before),
                       "imports must precede declarations");
            }
            auto name = expect(identifier, "a module name");
            std::string qualified = name == nullptr ? "" : name->rawValue;
            while (cursor.eat(dot) != nullptr) {
                auto component = expect(identifier, "a module name component");
                if (component == nullptr) break;
                qualified += "." + component->rawValue;
            }
            imports.push_back({std::move(qualified), spanFrom(before)});
            enforceItemBoundary(true);
            continue;
        }
        auto item = parseTopLevelItem();
        if (item != nullptr) {
            items.push_back(std::move(item));
        }
        if (cursor.position() == before) {
            report(DiagnosticId::unexpectedToken,
                   tokenSpan(cursor.peek()),
                   "unexpected token " + quotedToken(cursor.peek()) + " at file scope");
            cursor.advance();
        }
        enforceItemBoundary(true);
    }

    SourceSpan span = spanFrom(start);
    if (items.empty()) {
        span = insertionSpan();
    }
    auto root = std::make_shared<syntax::SourceFileSyntax>(span, std::move(items));
    root->imports = std::move(imports);
    return ParseResult { std::move(root), std::move(diagnostics) };
}

syntax::NodePtr Parser::parseTopLevelItem() {
    if (cursor.at(atSign)) {
        const size_t start = cursor.position();
        std::vector<syntax::AttributeSyntax> attributes;
        while (cursor.at(atSign)) attributes.push_back(parseAttribute());
        Token::Ptr modifier;
        if (isVisibility(cursor.peek()->kind)) modifier = cursor.advance();
        const bool compilerAttributes = preludeAnnotations && std::all_of(attributes.begin(), attributes.end(),
                [](const auto& attribute) {
                    return attribute.name != nullptr && (attribute.name->rawValue == "compiler_role" ||
                                                         attribute.name->rawValue == "compiler_transfer");
                });
        if (!cursor.at(kwFunc) && compilerAttributes) {
            auto declaration = parseTopLevelItem();
            if (declaration != nullptr &&
                (declaration->kind == syntax::Kind::structDecl || declaration->kind == syntax::Kind::enumDecl ||
                 declaration->kind == syntax::Kind::protocolDecl)) {
                std::static_pointer_cast<syntax::DeclSyntax>(declaration)->attributes = std::move(attributes);
                if (modifier != nullptr) {
                    declaration->visibility = visibilityFor(modifier->kind);
                    declaration->explicitVisibility = true;
                }
                declaration->span = spanFrom(start);
                return declaration;
            }
            report(DiagnosticId::unsupportedSyntax, spanFrom(start),
                   "compiler prelude annotations require a struct, enum, protocol or function");
            return declaration;
        }
        if (!cursor.at(kwFunc)) {
            report(DiagnosticId::unsupportedSyntax, spanFrom(start),
                   "declaration annotations are supported only on top-level functions");
            return parseTopLevelItem();
        }
        auto declaration = parseFunctionDecl(true);
        declaration->attributes = std::move(attributes);
        if (modifier != nullptr) {
            declaration->visibility = visibilityFor(modifier->kind);
            declaration->explicitVisibility = true;
        }
        declaration->span = spanFrom(start);
        return declaration;
    }
    if (isVisibility(cursor.peek()->kind)) {
        const auto modifier = cursor.advance();
        if (cursor.at(atSign)) {
            report(DiagnosticId::unexpectedToken, modifier->span,
                   "annotations must precede the visibility modifier");
        }
        auto declaration = parseTopLevelItem();
        if (declaration != nullptr) {
            if (declaration->explicitVisibility) {
                report(DiagnosticId::unexpectedToken, modifier->span,
                       "a declaration may have only one visibility modifier");
            }
            if (declaration->kind == syntax::Kind::extensionDecl) {
                report(DiagnosticId::unexpectedToken, modifier->span,
                       "an extension cannot have a visibility modifier; "
                       "annotate its methods instead");
            }
            declaration->visibility = visibilityFor(modifier->kind);
            declaration->explicitVisibility = true;
            declaration->span = coveringSpan(modifier->span, declaration->span);
        }
        return declaration;
    }
    if (cursor.at(invalid) || cursor.at(deferredKeyword)) {
        const auto token = cursor.advance();
        return std::make_shared<syntax::ErrorDeclSyntax>(tokenSpan(token));
    }

    // `linear struct`: `linear` is contextual, recognised only directly before `struct`.
    if (cursor.at(identifier) && cursor.peek()->rawValue == "linear" && cursor.at(kwStruct, 1) &&
        !cursor.peek(1)->startsLine) {
        const auto modifier = cursor.advance();
        auto declaration = parseStructDecl();
        declaration->isLinear = true;
        declaration->linearSpan = modifier->span;
        declaration->span = coveringSpan(modifier->span, declaration->span);
        return declaration;
    }

    switch (cursor.peek()->kind) {
        case kwLet:
        case kwVar:
            return parseBindingDecl(false);
        case kwFunc:
            return parseFunctionDecl();
        case kwStruct:
            return parseStructDecl();
        case kwEnum:
            return parseEnumDecl();
        case kwExtension:
            return parseExtensionDecl();
        case kwProtocol:
            return parseProtocolDecl();
        default:
            reportExpected(DiagnosticId::expectedDeclaration, "a top-level declaration");
            {
                const size_t start = cursor.position();
                if (!cursor.atEnd()) cursor.advance();
                synchronizeTopLevel();
                return std::make_shared<syntax::ErrorDeclSyntax>(spanFrom(start));
            }
    }
}

syntax::AttributeSyntax Parser::parseAttribute() {
    const size_t start = cursor.position();
    cursor.advance();
    auto name = expect(identifier, "an annotation name");
    std::vector<syntax::CallArgumentSyntax::Ptr> arguments;
    if (cursor.at(leftParen)) {
        arguments = parseArgumentClause();
    } else {
        reportExpected(DiagnosticId::expectedToken, "'(' to begin annotation arguments");
    }
    return {spanFrom(start), std::move(name), std::move(arguments)};
}

bool Parser::rejectMemberAnnotations() {
    if (!cursor.at(atSign)) return false;
    const size_t start = cursor.position();
    while (cursor.at(atSign)) parseAttribute();
    report(DiagnosticId::unsupportedSyntax, spanFrom(start),
           "declaration annotations are supported only on top-level functions, not on members");
    return true;
}

syntax::BindingDeclSyntax::Ptr Parser::parseBindingDecl(bool requireType) {
    const size_t start = cursor.position();
    auto keyword = cursor.advance();
    auto name = expect(identifier, "a binding name");

    syntax::TypePtr annotation;
    if (cursor.eat(colon) != nullptr) {
        annotation = parseType();
    } else if (requireType) {
        reportExpected(DiagnosticId::expectedToken, "':' and a stored-field type");
        addExpectedTokenFixIt(colon);
        annotation = std::make_shared<syntax::ErrorTypeSyntax>(insertionSpan());
    }

    syntax::ExprPtr initializer;
    if (cursor.eat(equal) != nullptr) {
        initializer = parseExpression();
        if (initializer == nullptr) {
            reportExpected(DiagnosticId::expectedExpression, "an initializer expression");
            initializer = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
    }

    return std::make_shared<syntax::BindingDeclSyntax>(
            spanFrom(start),
            std::move(keyword),
            std::move(name),
            std::move(annotation),
            std::move(initializer));
}

syntax::FunctionDeclSyntax::Ptr Parser::parseFunctionDecl(bool hasAttributes) {
    const size_t start = cursor.position();
    cursor.advance();
    auto name = expect(identifier, "a function name");
    auto genericParameters = cursor.at(less)
            ? parseGenericParameters()
            : std::vector<syntax::GenericParameterSyntax::Ptr> {};
    std::vector<syntax::ParameterDeclSyntax::Ptr> parameters;
    if (cursor.eat(leftParen) == nullptr) {
        reportExpected(DiagnosticId::expectedToken, "'(' to begin the parameter clause");
        addExpectedTokenFixIt(leftParen);
    } else {
        DelimiterScope delimiter(activeClosers, rightParen);
        if (!cursor.at(rightParen) && !cursor.atEnd()) {
            while (true) {
                const size_t before = cursor.position();
                parameters.push_back(parseParameter());
                if (cursor.position() == before) {
                    cursor.advance();
                }

                if (cursor.eat(comma) != nullptr) {
                    if (cursor.at(rightParen)) break;
                    continue;
                }
                if (cursor.at(rightParen) || cursor.atEnd()) break;

                reportMissingComma("expected ',' between function parameters");
                synchronizeList(rightParen);
                if (cursor.eat(comma) != nullptr) {
                    if (cursor.at(rightParen)) break;
                    continue;
                }
                break;
            }
        }
        expect(rightParen, "')'");
    }

    syntax::TypePtr returnType;
    if (cursor.eat(colon) != nullptr) {
        returnType = parseType();
    }

    // Body presence depends on the annotation's meaning, not on parser trust.
    // Semantic checking admits only c_extern without a body.
    auto body = cursor.at(leftCurly) || !hasAttributes ? parseBlock() : nullptr;
    auto declaration = std::make_shared<syntax::FunctionDeclSyntax>(
            spanFrom(start),
            std::move(name),
            std::move(parameters),
            std::move(returnType),
            std::move(body));
    declaration->genericParameters = std::move(genericParameters);
    return declaration;
}

syntax::ParameterDeclSyntax::Ptr Parser::parseParameter() {
    const size_t start = cursor.position();
    Token::Ptr collectToken;
    bool isCollect = false;
    while (cursor.at(atSign)) {
        const size_t attrStart = cursor.position();
        cursor.advance();
        Token::Ptr attrName;
        if (cursor.at(identifier)) {
            attrName = cursor.advance();
        }
        const auto skipParenGroup = [&]() {
            if (cursor.eat(leftParen) == nullptr) return;
            size_t depth = 1;
            while (!cursor.atEnd() && depth > 0) {
                if (cursor.at(leftParen)) ++depth;
                else if (cursor.at(rightParen)) --depth;
                cursor.advance();
            }
        };
        if (attrName != nullptr && attrName->rawValue == "collect") {
            if (cursor.at(leftParen)) {
                skipParenGroup();
                report(DiagnosticId::unsupportedSyntax, spanFrom(attrStart),
                       "'@collect' takes no arguments; write '@collect' before the parameter label");
            } else if (isCollect) {
                report(DiagnosticId::unsupportedSyntax, spanFrom(attrStart),
                       "duplicate '@collect' annotation on parameter");
            } else {
                collectToken = attrName;
                isCollect = true;
            }
        } else {
            skipParenGroup();
            report(DiagnosticId::unsupportedSyntax, spanFrom(attrStart),
                   "only '@collect' is supported as a parameter annotation");
        }
    }
    auto label = expect(identifier, "a parameter label");
    auto name = label;
    if (cursor.at(identifier, 0) && cursor.at(colon, 1)) {
        name = cursor.advance();
    }
    expect(colon, "':' after the parameter name");
    Token::Ptr accessKeyword;
    if (cursor.at(kwInout) || cursor.at(kwBorrowing) ||
        cursor.at(kwConsuming) || cursor.at(kwInitializing)) {
        accessKeyword = cursor.advance();
    }
    auto type = parseType();
    syntax::ExprPtr defaultValue;
    if (cursor.eat(equal) != nullptr) {
        defaultValue = parseExpression();
        if (defaultValue == nullptr) {
            reportExpected(DiagnosticId::expectedExpression, "a default value after '='");
            defaultValue = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
    }
    auto parameter = std::make_shared<syntax::ParameterDeclSyntax>(
            spanFrom(start),
            std::move(label),
            std::move(name),
            std::move(accessKeyword),
            std::move(type),
            std::move(defaultValue));
    parameter->collectToken = std::move(collectToken);
    parameter->isCollect = isCollect;
    return parameter;
}

bool Parser::isMethodStart() const {
    size_t offset = 0;
    if (isVisibility(cursor.peek()->kind)) ++offset;
    if (cursor.at(kwMutating, offset) || cursor.at(kwConsuming, offset) ||
        cursor.at(kwBorrowing, offset)) {
        ++offset;
    }
    return cursor.at(kwFunc, offset);
}

bool Parser::isDeinitStart() const {
    size_t offset = 0;
    if (isVisibility(cursor.peek()->kind)) ++offset;
    if (cursor.at(kwMutating, offset) || cursor.at(kwConsuming, offset) ||
        cursor.at(kwBorrowing, offset)) {
        ++offset;
    }
    return cursor.at(kwDeinit, offset);
}

syntax::FunctionDeclSyntax::Ptr Parser::parseDeinitDecl() {
    const size_t start = cursor.position();
    if (isVisibility(cursor.peek()->kind)) {
        report(DiagnosticId::invalidDeinit, tokenSpan(cursor.peek()),
               "a deinit takes no visibility modifier");
        cursor.advance();
    }
    if (cursor.at(kwMutating) || cursor.at(kwConsuming) || cursor.at(kwBorrowing)) {
        report(DiagnosticId::invalidDeinit, tokenSpan(cursor.peek()),
               "a deinit takes no receiver modifier");
        cursor.advance();
    }
    auto name = cursor.advance();

    if (cursor.eat(leftParen) == nullptr) {
        reportExpected(DiagnosticId::expectedToken, "'(' after 'deinit'");
        addExpectedTokenFixIt(leftParen);
    } else {
        DelimiterScope delimiter(activeClosers, rightParen);
        if (!cursor.at(rightParen) && !cursor.atEnd()) {
            report(DiagnosticId::invalidDeinit, tokenSpan(cursor.peek()),
                   "a deinit takes no parameters");
            synchronizeList(rightParen);
        }
        expect(rightParen, "')'");
    }

    if (cursor.at(colon)) {
        report(DiagnosticId::invalidDeinit, tokenSpan(cursor.peek()),
               "a deinit has no return type");
        cursor.advance();
        parseType();
    }

    auto body = parseBlock();
    // The body may mutate the stored fields of `self`, so the receiver is `inout`.
    const auto position = name;
    auto mutating = std::make_shared<Token>(
            kwMutating, "mutating", position->span, position->lineNumber, position->columnAt, false);
    std::vector<syntax::ParameterDeclSyntax::Ptr> parameters;
    parameters.push_back(makeReceiverParameter(mutating, name));
    return std::make_shared<syntax::FunctionDeclSyntax>(
            spanFrom(start),
            std::move(name),
            std::move(parameters),
            nullptr,
            std::move(body));
}

bool Parser::isNestedMethodStart(uint32_t declarationColumn) const {
    return isMethodStart() &&
           !(cursor.peek()->startsLine && cursor.peek()->columnAt <= declarationColumn);
}

bool Parser::isNestedAnnotation(uint32_t declarationColumn) const {
    return cursor.at(atSign) && cursor.peek()->startsLine && cursor.peek()->columnAt > declarationColumn;
}

uint32_t Parser::declarationColumn(size_t keyword) const {
    const auto token = cursor.tokenAt(keyword);
    if (keyword > 0 && !token->startsLine) {
        const auto before = cursor.tokenAt(keyword - 1);
        if (isVisibility(before->kind)) return before->columnAt;
        // `linear struct`: the declaration starts at the contextual modifier.
        if (before->kind == identifier && before->rawValue == "linear") {
            if (keyword > 1 && !before->startsLine) {
                const auto outer = cursor.tokenAt(keyword - 2);
                if (isVisibility(outer->kind)) return outer->columnAt;
            }
            return before->columnAt;
        }
    }
    return token->columnAt;
}

syntax::FunctionDeclSyntax::Ptr Parser::parseMethodDecl() {
    const size_t start = cursor.position();
    Token::Ptr visibility;
    if (isVisibility(cursor.peek()->kind)) visibility = cursor.advance();
    Token::Ptr effect;
    if (cursor.at(kwMutating) || cursor.at(kwConsuming) || cursor.at(kwBorrowing)) {
        effect = cursor.advance();
    }

    auto declaration = parseFunctionDecl();
    declaration->parameters.insert(
            declaration->parameters.begin(),
            makeReceiverParameter(effect, declaration->name));
    if (visibility != nullptr) {
        declaration->visibility = visibilityFor(visibility->kind);
        declaration->explicitVisibility = true;
    }
    declaration->span = spanFrom(start);
    return declaration;
}

// Desugars the receiver into an ordinary leading `self: <effect> Self`
// parameter, so later stages need no separate receiver representation:
// `mutating` is `inout`, `consuming` is `consuming`, the default is borrowing.
syntax::ParameterDeclSyntax::Ptr Parser::makeReceiverParameter(
        const Token::Ptr& effect, const Token::Ptr& anchor) {
    const auto& position = anchor != nullptr ? anchor : cursor.peek();
    const auto span = position->span;
    const auto line = position->lineNumber;
    const auto column = position->columnAt;

    auto self = std::make_shared<Token>(kwSelf, "self", span, line, column, false);
    Token::Ptr access;
    if (effect != nullptr && effect->kind == kwMutating) {
        access = std::make_shared<Token>(kwInout, "inout", effect->span, line, column, false);
    } else {
        access = effect;
    }
    auto selfName = std::make_shared<Token>(identifier, "Self", span, line, column, false);
    auto type = std::make_shared<syntax::NominalTypeSyntax>(
            span, std::move(selfName), std::vector<syntax::TypePtr> {});
    auto receiver = std::make_shared<syntax::ParameterDeclSyntax>(
            span, self, self, std::move(access), std::move(type));
    receiver->isReceiver = true;
    return receiver;
}

syntax::ExtensionDeclSyntax::Ptr Parser::parseExtensionDecl() {
    const size_t start = cursor.position();
    const auto column = declarationColumn(start);
    cursor.advance();
    auto extended = parseType();
    // `extension T: P` (spec 20.3): the extended type is nominal, an array or a dictionary, so
    // `extension (Int): Int: P` is not confusingly valid.
    if (extended != nullptr && (extended->kind == syntax::Kind::functionType ||
                                extended->kind == syntax::Kind::optionalType ||
                                extended->kind == syntax::Kind::unitType)) {
        report(DiagnosticId::unsupportedSyntax, extended->span,
               "an extension must name a struct, enum, array or dictionary type");
    }
    std::vector<syntax::TypePtr> conformances;
    if (cursor.eat(colon) != nullptr) {
        while (true) {
            conformances.push_back(parseType());
            if (cursor.eat(comma) == nullptr) break;
        }
    }

    std::vector<syntax::FunctionDeclSyntax::Ptr> methods;
    if (cursor.eat(leftCurly) == nullptr) {
        reportExpected(DiagnosticId::expectedBlock, "'{' to begin the extension body");
        auto declaration = std::make_shared<syntax::ExtensionDeclSyntax>(
                spanFrom(start), std::move(extended), std::move(methods));
        declaration->conformances = std::move(conformances);
        return declaration;
    }
    DelimiterScope delimiter(activeClosers, rightCurly);

    while (!cursor.at(rightCurly) && !cursor.atEnd()) {
        if (cursor.peek()->startsLine && cursor.peek()->columnAt <= column &&
            isTopLevelStart(cursor.peek())) {
            break;
        }
        const size_t before = cursor.position();
        if (rejectMemberAnnotations()) continue;
        if (isDeinitStart()) {
            auto misplaced = parseDeinitDecl();
            report(DiagnosticId::invalidDeinit, misplaced->span,
                   "a deinit belongs in the struct body, not in an extension");
        } else if (isNestedMethodStart(column)) {
            methods.push_back(parseMethodDecl());
        } else if (cursor.at(invalid) || cursor.at(deferredKeyword)) {
            cursor.advance();
        } else {
            report(DiagnosticId::unsupportedSyntax,
                   tokenSpan(cursor.peek()),
                   "only methods are supported in an extension");
            cursor.advance();
            synchronizeBlock();
        }
        if (cursor.position() == before) cursor.advance();
        enforceItemBoundary(false);
    }
    expect(rightCurly, "'}' to close the extension body");

    auto declaration = std::make_shared<syntax::ExtensionDeclSyntax>(
            spanFrom(start), std::move(extended), std::move(methods));
    declaration->conformances = std::move(conformances);
    return declaration;
}

syntax::ProtocolDeclSyntax::Ptr Parser::parseProtocolDecl() {
    const size_t start = cursor.position();
    const auto column = declarationColumn(start);
    cursor.advance();
    auto name = expect(identifier, "a protocol name");

    std::vector<syntax::FunctionDeclSyntax::Ptr> requirements;
    if (cursor.eat(leftCurly) == nullptr) {
        reportExpected(DiagnosticId::expectedBlock, "'{' to begin the protocol body");
        return std::make_shared<syntax::ProtocolDeclSyntax>(
                spanFrom(start), std::move(name), std::move(requirements));
    }
    DelimiterScope delimiter(activeClosers, rightCurly);

    while (!cursor.at(rightCurly) && !cursor.atEnd()) {
        if (cursor.peek()->startsLine && cursor.peek()->columnAt <= column &&
            isTopLevelStart(cursor.peek())) {
            break;
        }
        const size_t before = cursor.position();
        if (rejectMemberAnnotations()) continue;
        if (isNestedMethodStart(column)) {
            // Parsed as a method whose body is optional; the type checker reports a body,
            // a visibility or type parameters (spec 20.2).
            const size_t requirementStart = cursor.position();
            Token::Ptr visibility;
            if (isVisibility(cursor.peek()->kind)) visibility = cursor.advance();
            Token::Ptr effect;
            if (cursor.at(kwMutating) || cursor.at(kwConsuming) || cursor.at(kwBorrowing)) {
                effect = cursor.advance();
            }
            auto requirement = parseFunctionDecl(true);
            requirement->parameters.insert(
                    requirement->parameters.begin(),
                    makeReceiverParameter(effect, requirement->name));
            if (visibility != nullptr) {
                requirement->visibility = visibilityFor(visibility->kind);
                requirement->explicitVisibility = true;
            }
            requirement->span = spanFrom(requirementStart);
            requirements.push_back(std::move(requirement));
        } else if (cursor.at(invalid) || cursor.at(deferredKeyword)) {
            cursor.advance();
        } else {
            report(DiagnosticId::unsupportedSyntax,
                   tokenSpan(cursor.peek()),
                   "only method requirements are supported in a protocol");
            cursor.advance();
            synchronizeBlock();
        }
        if (cursor.position() == before) cursor.advance();
        enforceItemBoundary(false);
    }
    expect(rightCurly, "'}' to close the protocol body");

    return std::make_shared<syntax::ProtocolDeclSyntax>(
            spanFrom(start), std::move(name), std::move(requirements));
}

std::vector<syntax::GenericParameterSyntax::Ptr> Parser::parseGenericParameters() {
    std::vector<syntax::GenericParameterSyntax::Ptr> parameters;
    cursor.advance();
    DelimiterScope delimiter(activeClosers, greater);
    if (cursor.at(greater)) {
        reportExpected(DiagnosticId::expectedToken, "a type parameter name");
    }
    while (!cursor.at(greater) && !cursor.atEnd()) {
        const size_t start = cursor.position();
        auto name = expect(identifier, "a type parameter name");
        std::vector<syntax::TypePtr> constraints;
        if (cursor.eat(colon) != nullptr) {
            while (true) {
                constraints.push_back(parseType());
                if (cursor.eat(ampersand) == nullptr) break;
            }
        }
        parameters.push_back(std::make_shared<syntax::GenericParameterSyntax>(
                spanFrom(start), std::move(name), std::move(constraints)));
        if (cursor.position() == start) cursor.advance();
        if (cursor.eat(comma) == nullptr) break;
    }
    expect(greater, "'>' to close the type parameter list");
    return parameters;
}

syntax::StructDeclSyntax::Ptr Parser::parseStructDecl() {
    const size_t start = cursor.position();
    const auto column = declarationColumn(start);
    cursor.advance();
    auto name = expect(identifier, "a struct name");
    auto genericParameters = cursor.at(less) ? parseGenericParameters()
                                             : std::vector<syntax::GenericParameterSyntax::Ptr> {};

    if (cursor.eat(leftCurly) == nullptr) {
        reportExpected(DiagnosticId::expectedBlock, "'{' to begin the struct body");
        auto incomplete = std::make_shared<syntax::StructDeclSyntax>(
                spanFrom(start), std::move(name), std::vector<syntax::StructFieldDeclSyntax::Ptr> {});
        incomplete->genericParameters = std::move(genericParameters);
        return incomplete;
    }
    DelimiterScope delimiter(activeClosers, rightCurly);

    std::vector<syntax::StructFieldDeclSyntax::Ptr> fields;
    std::vector<syntax::FunctionDeclSyntax::Ptr> methods;
    syntax::FunctionDeclSyntax::Ptr deinitializer;
    while (!cursor.at(rightCurly) && !cursor.atEnd()) {
        const size_t before = cursor.position();
        // An annotation at or left of the struct begins the next top-level
        // declaration, as in an unclosed body.
        if (cursor.at(atSign) && cursor.peek()->startsLine && !isNestedAnnotation(column)) break;
        if (preludeAnnotations && cursor.at(atSign)) {
            std::vector<syntax::AttributeSyntax> attributes;
            while (cursor.at(atSign)) attributes.push_back(parseAttribute());
            const bool allowed = std::all_of(attributes.begin(), attributes.end(), [](const auto& attribute) {
                return attribute.name != nullptr && attribute.name->rawValue == "compiler_role";
            });
            if (!allowed || !isNestedMethodStart(column)) {
                report(DiagnosticId::unsupportedSyntax, spanFrom(before),
                       "compiler prelude member metadata requires a method role");
                continue;
            }
            auto method = parseMethodDecl();
            method->attributes = std::move(attributes);
            method->span = spanFrom(before);
            methods.push_back(std::move(method));
            enforceItemBoundary(false);
            continue;
        }
        if (rejectMemberAnnotations()) continue;
        if (isDeinitStart() &&
            !(cursor.peek()->startsLine && cursor.peek()->columnAt <= column)) {
            auto parsed = parseDeinitDecl();
            if (deinitializer != nullptr) {
                report(DiagnosticId::invalidDeinit, parsed->span, "a struct may have only one deinit");
            } else {
                deinitializer = std::move(parsed);
            }
            if (cursor.position() == before) cursor.advance();
            enforceItemBoundary(false);
            continue;
        }
        if (isNestedMethodStart(column)) {
            methods.push_back(parseMethodDecl());
            if (cursor.position() == before) cursor.advance();
            enforceItemBoundary(false);
            continue;
        }
        if (cursor.peek()->startsLine &&
            (cursor.at(kwFunc) || cursor.at(kwStruct) || cursor.at(kwEnum) ||
             cursor.at(kwExtension) || cursor.at(kwProtocol))) {
            break;
        }
        Token::Ptr modifier;
        if (isVisibility(cursor.peek()->kind)) modifier = cursor.advance();
        if (cursor.at(kwLet) || cursor.at(kwVar)) {
            fields.push_back(parseStructField());
            if (modifier != nullptr) {
                fields.back()->visibility = visibilityFor(modifier->kind);
                fields.back()->explicitVisibility = true;
                fields.back()->span = coveringSpan(modifier->span, fields.back()->span);
            }
        } else if (cursor.at(invalid) || cursor.at(deferredKeyword)) {
            cursor.advance();
        } else {
            report(DiagnosticId::unsupportedSyntax,
                   tokenSpan(cursor.peek()),
                   "only stored 'let' and 'var' fields are supported in a Parser MVP struct");
            cursor.advance();
            synchronizeBlock();
        }
        if (cursor.position() == before) cursor.advance();
        enforceItemBoundary(false);
    }
    expect(rightCurly, "'}' to close the struct body");

    auto declaration = std::make_shared<syntax::StructDeclSyntax>(
            spanFrom(start), std::move(name), std::move(fields));
    declaration->genericParameters = std::move(genericParameters);
    declaration->methods = std::move(methods);
    declaration->deinitializer = std::move(deinitializer);
    return declaration;
}

syntax::StructFieldDeclSyntax::Ptr Parser::parseStructField() {
    const size_t start = cursor.position();
    auto keyword = cursor.advance();
    auto name = expect(identifier, "a stored-field name");
    expect(colon, "':' and a stored-field type");
    auto type = parseType();

    syntax::ExprPtr initializer;
    if (cursor.eat(equal) != nullptr) {
        initializer = parseExpression();
        if (initializer == nullptr) {
            reportExpected(DiagnosticId::expectedExpression, "a stored-field initializer");
            initializer = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
    }

    return std::make_shared<syntax::StructFieldDeclSyntax>(
            spanFrom(start),
            std::move(keyword),
            std::move(name),
            std::move(type),
            std::move(initializer));
}

syntax::EnumDeclSyntax::Ptr Parser::parseEnumDecl() {
    const size_t start = cursor.position();
    const auto column = declarationColumn(start);
    cursor.advance();
    auto name = expect(identifier, "an enum name");
    auto genericParameters = cursor.at(less) ? parseGenericParameters()
                                             : std::vector<syntax::GenericParameterSyntax::Ptr> {};
    if (cursor.eat(leftCurly) == nullptr) {
        reportExpected(DiagnosticId::expectedBlock, "'{' to begin the enum body");
        auto incomplete = std::make_shared<syntax::EnumDeclSyntax>(
                spanFrom(start), std::move(name), std::vector<syntax::EnumCaseDeclSyntax::Ptr> {});
        incomplete->genericParameters = std::move(genericParameters);
        return incomplete;
    }
    DelimiterScope delimiter(activeClosers, rightCurly);

    std::vector<syntax::EnumCaseDeclSyntax::Ptr> cases;
    if (cursor.at(rightCurly)) {
        report(DiagnosticId::missingListElement,
               insertionSpan(),
               "an enum must declare at least one case");
    }

    while (!cursor.at(rightCurly) && !cursor.atEnd()) {
        if (isNestedMethodStart(column) || isDeinitStart()) break;
        if (cursor.at(atSign) && (!cursor.peek()->startsLine || isNestedAnnotation(column))) {
            // Annotated case or method: report once, then parse what follows
            // as usual (a method ends the case list on the next iteration).
            rejectMemberAnnotations();
            continue;
        }
        if (cursor.peek()->startsLine && isTopLevelStart(cursor.peek())) {
            break;
        }
        const size_t before = cursor.position();
        if (cursor.at(identifier)) {
            cases.push_back(parseEnumCaseDecl());
        } else if (cursor.at(invalid) || cursor.at(deferredKeyword)) {
            cursor.advance();
        } else {
            reportExpected(DiagnosticId::expectedIdentifier, "an enum case name");
            cursor.advance();
            synchronizeList(rightCurly);
        }
        if (cursor.position() == before) cursor.advance();

        if (cursor.eat(comma) != nullptr) {
            if (cursor.at(rightCurly)) break;
            continue;
        }
        if (cursor.at(rightCurly) || cursor.atEnd() || isNestedMethodStart(column) ||
            isDeinitStart() || isNestedAnnotation(column)) {
            break;
        }

        reportMissingComma("expected ',' between enum cases");
        if (!cursor.at(identifier) || !cursor.peek()->startsLine) {
            synchronizeList(rightCurly);
            cursor.eat(comma);
        }
    }

    // Methods follow the cases.
    std::vector<syntax::FunctionDeclSyntax::Ptr> methods;
    while (!cursor.at(rightCurly) && !cursor.atEnd()) {
        if (cursor.peek()->startsLine && cursor.peek()->columnAt <= column &&
            isTopLevelStart(cursor.peek())) {
            break;
        }
        const size_t before = cursor.position();
        if (rejectMemberAnnotations()) continue;
        if (isDeinitStart()) {
            auto misplaced = parseDeinitDecl();
            report(DiagnosticId::invalidDeinit, misplaced->span,
                   "a deinit is only allowed in a struct body, not in an enum");
        } else if (isNestedMethodStart(column)) {
            methods.push_back(parseMethodDecl());
        } else if (cursor.at(invalid) || cursor.at(deferredKeyword)) {
            cursor.advance();
        } else {
            report(DiagnosticId::unsupportedSyntax,
                   tokenSpan(cursor.peek()),
                   "only methods may follow the cases of an enum");
            cursor.advance();
            synchronizeBlock();
        }
        if (cursor.position() == before) cursor.advance();
        enforceItemBoundary(false);
    }
    expect(rightCurly, "'}' to close the enum body");

    auto declaration = std::make_shared<syntax::EnumDeclSyntax>(
            spanFrom(start), std::move(name), std::move(cases));
    declaration->genericParameters = std::move(genericParameters);
    declaration->methods = std::move(methods);
    return declaration;
}

syntax::EnumCaseDeclSyntax::Ptr Parser::parseEnumCaseDecl() {
    const size_t start = cursor.position();
    auto name = cursor.advance();
    const auto payloadOpen = cursor.eat(leftParen);
    const bool hasPayloadClause = payloadOpen != nullptr;
    std::vector<syntax::AssociatedTypeSyntax::Ptr> associatedTypes;

    if (hasPayloadClause) {
        DelimiterScope delimiter(activeClosers, rightParen);
        if (cursor.at(rightParen)) {
            report(DiagnosticId::missingListElement,
                   insertionSpan(),
                   "an enum payload clause cannot be empty");
            const auto close = cursor.peek();
            if (spanEnd(tokenSpan(payloadOpen)) == close->span.offset) {
                addTokenDeletionFixIt(
                        coveringSpan(tokenSpan(payloadOpen), tokenSpan(close)),
                        "remove the empty payload clause");
            }
        } else {
            while (!cursor.at(rightParen) && !cursor.atEnd()) {
                const size_t before = cursor.position();
                associatedTypes.push_back(parseAssociatedType());
                if (cursor.position() == before) cursor.advance();

                if (cursor.eat(comma) != nullptr) {
                    if (cursor.at(rightParen)) break;
                    continue;
                }
                if (cursor.at(rightParen) || cursor.atEnd()) break;
                reportMissingComma("expected ',' between enum associated types");
                synchronizeList(rightParen);
                if (cursor.eat(comma) == nullptr) break;
            }
        }
        expect(rightParen, "')' to close the enum payload");
    }

    return std::make_shared<syntax::EnumCaseDeclSyntax>(
            spanFrom(start),
            std::move(name),
            hasPayloadClause,
            std::move(associatedTypes));
}

syntax::AssociatedTypeSyntax::Ptr Parser::parseAssociatedType() {
    const size_t start = cursor.position();
    Token::Ptr label;
    if (cursor.at(identifier) && cursor.at(colon, 1)) {
        label = cursor.advance();
        cursor.advance();
    }
    auto type = parseType();
    return std::make_shared<syntax::AssociatedTypeSyntax>(
            spanFrom(start), std::move(label), std::move(type));
}

syntax::TypePtr Parser::parseType() {
    const size_t start = cursor.position();
    NestingScope nestingScope(*this);
    if (!nestingScope.ok()) return std::make_shared<syntax::ErrorTypeSyntax>(spanFrom(start));
    auto type = parseTypePrimary();
    if (type == nullptr) {
        reportExpected(DiagnosticId::expectedType, "a type");
        if (!cursor.at(comma) && !cursor.at(colon) &&
            !cursor.at(rightParen) && !cursor.at(rightSquare) &&
            !cursor.at(greater) && !cursor.at(leftCurly) &&
            !cursor.at(equal) && !cursor.atEnd()) {
            cursor.advance();
        }
        return std::make_shared<syntax::ErrorTypeSyntax>(spanFrom(start));
    }

    if (cursor.eat(question) != nullptr) {
        type = std::make_shared<syntax::OptionalTypeSyntax>(spanFrom(start), std::move(type));
    } else if (const auto qq = cursor.eat(questionQuestion)) {
        report(DiagnosticId::unsupportedSyntax,
               tokenSpan(qq),
               "nested optional types are written 'Optional<T?>', not 'T??'");
        type = std::make_shared<syntax::OptionalTypeSyntax>(spanFrom(start), std::move(type));
    }
    return type;
}

syntax::TypePtr Parser::parseTypePrimary() {
    const size_t start = cursor.position();
    if (cursor.at(leftParen)) return parseParenthesizedType();
    if (cursor.at(identifier)) {
        auto name = cursor.advance();
        if (cursor.at(dot)) {
            name = std::make_shared<Token>(*name);
            while (cursor.eat(dot) != nullptr) {
                auto component = expect(identifier, "a qualified type name");
                if (component == nullptr) break;
                name->rawValue += "." + component->rawValue;
                name->span = coveringSpan(name->span, component->span);
            }
        }
        std::vector<syntax::TypePtr> arguments;
        if (cursor.eat(less) != nullptr) {
            DelimiterScope delimiter(activeClosers, greater);
            if (cursor.at(greater)) {
                report(DiagnosticId::missingListElement,
                       insertionSpan(),
                       "a generic argument list cannot be empty");
            } else {
                while (!cursor.at(greater) && !cursor.atEnd()) {
                    const size_t before = cursor.position();
                    arguments.push_back(parseType());
                    if (cursor.position() == before) cursor.advance();
                    if (cursor.eat(comma) != nullptr) {
                        if (cursor.at(greater)) break;
                        continue;
                    }
                    if (cursor.at(greater) || cursor.atEnd()) break;
                                        reportMissingComma("expected ',' between generic type arguments");
                    synchronizeList(greater);
                    if (cursor.eat(comma) == nullptr) break;
                }
            }
            expect(greater, "'>' to close generic type arguments");
        }
        return std::make_shared<syntax::NominalTypeSyntax>(
                spanFrom(start), std::move(name), std::move(arguments));
    }

    if (cursor.eat(leftSquare) != nullptr) {
        DelimiterScope delimiter(activeClosers, rightSquare);
        auto first = parseType();
        if (cursor.eat(colon) != nullptr) {
            auto second = parseType();
            expect(rightSquare, "']' to close a dictionary type");
            return std::make_shared<syntax::DictionaryTypeSyntax>(
                    spanFrom(start), std::move(first), std::move(second));
        }
        expect(rightSquare, "']' to close an array type");
        return std::make_shared<syntax::ArrayTypeSyntax>(spanFrom(start), std::move(first));
    }

    return nullptr;
}

// `()`, a function type `(E1 T1, ...): R` (spec 2.3.1), or a function type in parentheses. A list
// followed by `:` is always a function type, so `[(): Int]` is an array of functions.
syntax::TypePtr Parser::parseParenthesizedType() {
    const size_t start = cursor.position();
    cursor.advance();
    std::vector<syntax::FunctionTypeSyntax::Parameter> parameters;
    {
        DelimiterScope delimiter(activeClosers, rightParen);
        while (!cursor.at(rightParen) && !cursor.atEnd()) {
            const size_t before = cursor.position();
            if (cursor.at(identifier) && cursor.at(colon, 1)) {
                const auto label = cursor.advance();
                cursor.advance();
                report(DiagnosticId::labeledFunctionTypeParameter, tokenSpan(label),
                       "a function type's parameters have no labels; remove '" + label->rawValue + ":'");
            }
            Token::Ptr accessKeyword;
            if (cursor.at(kwBorrowing) || cursor.at(kwInout) || cursor.at(kwConsuming) ||
                cursor.at(kwInitializing)) {
                accessKeyword = cursor.advance();
            }
            parameters.push_back({ std::move(accessKeyword), parseType() });
            if (cursor.position() == before) cursor.advance();
            if (cursor.eat(comma) != nullptr) {
                if (cursor.at(rightParen)) break;
                continue;
            }
            if (cursor.at(rightParen) || cursor.atEnd()) break;
            reportMissingComma("expected ',' between function type parameters");
            synchronizeList(rightParen);
            if (cursor.eat(comma) == nullptr) break;
        }
    }
    expect(rightParen, "')' to close a function type");

    if (cursor.eat(colon) != nullptr) {
        auto result = parseType();
        return std::make_shared<syntax::FunctionTypeSyntax>(
                spanFrom(start), std::move(parameters), std::move(result));
    }
    if (parameters.empty()) return std::make_shared<syntax::UnitTypeSyntax>(spanFrom(start));
    if (parameters.size() == 1 && parameters[0].accessKeyword == nullptr) {
        auto inner = std::move(parameters[0].type);
        if (inner->kind != syntax::Kind::functionType && inner->kind != syntax::Kind::errorType) {
            report(DiagnosticId::parenthesizedType, spanFrom(start),
                   "parentheses around a type are allowed only around a function type");
        }
        return inner;
    }
    report(DiagnosticId::missingFunctionTypeResult, insertionSpan(),
           "a function type needs a result type; write ': ()' for a function that returns nothing");
    auto result = std::make_shared<syntax::UnitTypeSyntax>(insertionSpan());
    return std::make_shared<syntax::FunctionTypeSyntax>(
            spanFrom(start), std::move(parameters), std::move(result));
}

syntax::BlockExprSyntax::Ptr Parser::parseBlock() {
    const size_t start = cursor.position();
    NestingScope nestingScope(*this);
    if (!nestingScope.ok()) {
        return std::make_shared<syntax::BlockExprSyntax>(insertionSpan(), std::vector<syntax::NodePtr> {});
    }
    if (cursor.eat(leftCurly) == nullptr) {
        reportExpected(DiagnosticId::expectedBlock, "a '{ ... }' block");
        return std::make_shared<syntax::BlockExprSyntax>(
                insertionSpan(), std::vector<syntax::NodePtr> {});
    }
    DelimiterScope delimiter(activeClosers, rightCurly);
    TrailingBlockScope trailingScope(allowTrailingBlock, true);

    std::vector<syntax::NodePtr> items;
    while (!cursor.at(rightCurly) && !cursor.atEnd()) {
        if (cursor.peek()->startsLine &&
            (cursor.at(kwFunc) || cursor.at(kwStruct) || cursor.at(kwEnum) ||
             cursor.at(kwExtension) || cursor.at(kwMutating) || cursor.at(kwProtocol))) {
            break;
        }
        const size_t before = cursor.position();
        auto item = parseBlockItem();
        for (auto& pending : pendingItems) items.push_back(std::move(pending));
        pendingItems.clear();
        if (item != nullptr) items.push_back(std::move(item));
        if (cursor.position() == before) {
            report(DiagnosticId::unexpectedToken,
                   tokenSpan(cursor.peek()),
                   "unexpected token " + quotedToken(cursor.peek()) + " in block");
            cursor.advance();
        }
        enforceItemBoundary(false);
    }
    expect(rightCurly, "'}' to close the block");
    return std::make_shared<syntax::BlockExprSyntax>(spanFrom(start), std::move(items));
}

syntax::NodePtr Parser::parseBlockItem() {
    if (cursor.at(invalid) || cursor.at(deferredKeyword)) {
        const auto token = cursor.advance();
        return std::make_shared<syntax::ErrorExprSyntax>(tokenSpan(token));
    }
    if (cursor.at(kwLet) || cursor.at(kwVar)) {
        return parseBindingDecl(false);
    }
    if (cursor.at(kwWhile)) {
        return parseWhileStmt();
    }
    if (cursor.at(kwFor)) {
        return parseForStmt();
    }
    if (const auto token = cursor.eat(kwBreak)) {
        return std::make_shared<syntax::BreakStmtSyntax>(tokenSpan(token));
    }
    if (const auto token = cursor.eat(kwContinue)) {
        return std::make_shared<syntax::ContinueStmtSyntax>(tokenSpan(token));
    }
    if (isExpressionStart(cursor.peek())) {
        return parseExpression();
    }

    reportExpected(DiagnosticId::expectedExpression, "a block item");
    const size_t start = cursor.position();
    if (!cursor.atEnd() && !cursor.at(rightCurly)) cursor.advance();
    return std::make_shared<syntax::ErrorExprSyntax>(spanFrom(start));
}

syntax::WhileStmtSyntax::Ptr Parser::parseWhileStmt() {
    const size_t start = cursor.position();
    cursor.advance();
    syntax::ExprPtr condition;
    {
        TrailingBlockScope trailingScope(allowTrailingBlock, false);
        condition = parseExpression();
    }
    if (condition == nullptr) {
        reportExpected(DiagnosticId::expectedExpression, "a while condition");
        condition = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
    }
    auto body = parseBlock();
    return std::make_shared<syntax::WhileStmtSyntax>(
            spanFrom(start), std::move(condition), std::move(body));
}

// `for x in source { body }` is rewritten into the loops the compiler already has,
// so every later stage sees ordinary bindings and a `while`:
//
//   let $for1 = source;  var $for1i = -1
//   while $for1i + 1 < $for1.count { $for1i += 1; let x = $for1[$for1i]; body }
//
//   for i in a..<b  ->  var next = a; var end = next; end = b
//                       while next < end { let i = next; next += 1; body }
//
// The source is evaluated once into a hidden copy, so mutating the original inside
// the body does not change the iteration. `continue` re-tests the loop condition,
// which is why the counter advances at the top of the body. `a...b` stops after the
// last value without computing b + 1, so it cannot overflow.
syntax::NodePtr Parser::parseForStmt() {
    const size_t start = cursor.position();
    const auto forToken = cursor.advance();
    if (cursor.at(ampersand)) {
        report(DiagnosticId::unsupportedSyntax, tokenSpan(cursor.peek()),
               "inout iteration ('for &x in') is not supported");
        cursor.advance();
    }
    Token::Ptr variable;
    if (cursor.at(identifier)) {
        variable = cursor.advance();
    } else if (cursor.at(wildcard)) {
        cursor.advance();
    } else {
        reportExpected(DiagnosticId::expectedPattern, "a loop variable name or '_'");
    }
    expect(kwIn, "'in' after the loop variable");

    syntax::ExprPtr lower;
    syntax::ExprPtr upper;
    bool isRange = false;
    bool inclusive = false;
    {
        TrailingBlockScope trailingScope(allowTrailingBlock, false);
        lower = parsePrecedence(6);
        if (lower == nullptr) {
            reportExpected(DiagnosticId::expectedExpression, "a collection or range to iterate");
            lower = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
        if (cursor.at(dotDotLess) || cursor.at(dotDotDot)) {
            isRange = true;
            inclusive = cursor.advance()->kind == dotDotDot;
            upper = parsePrecedence(6);
            if (upper == nullptr) {
                reportExpected(DiagnosticId::expectedExpression, "the end of the range");
                upper = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
            }
        }
    }
    auto body = parseBlock();

    const SourceSpan span = coveringSpan(tokenSpan(forToken), lower->span);
    const size_t number = ++forLoopCount;
    const auto hidden = [&](const std::string& suffix) {
        return "$for" + std::to_string(number) + suffix;
    };
    const auto token = [&](TokenKind kind, const std::string& text) {
        return std::make_shared<Token>(
                kind, text, span, forToken->lineNumber, forToken->columnAt, false);
    };
    const auto name = [&](const std::string& text) -> syntax::ExprPtr {
        return std::make_shared<syntax::NameExprSyntax>(span, token(identifier, text));
    };
    const auto number_ = [&](int64_t value) -> syntax::ExprPtr {
        auto literal = token(decimalLiteral, std::to_string(value));
        literal->intValue = value;
        return std::make_shared<syntax::LiteralExprSyntax>(span, literal);
    };
    const auto binary = [&](TokenKind kind, const std::string& text, syntax::ExprPtr left,
            syntax::ExprPtr right) -> syntax::ExprPtr {
        return std::make_shared<syntax::BinaryExprSyntax>(
                span, token(kind, text), std::move(left), std::move(right));
    };
    const auto assign = [&](TokenKind kind, const std::string& text, const std::string& target,
            syntax::ExprPtr value) -> syntax::NodePtr {
        return std::make_shared<syntax::AssignmentExprSyntax>(
                span, token(kind, text), name(target), std::move(value));
    };
    const auto declare = [&](TokenKind keyword, const Token::Ptr& named,
            syntax::ExprPtr initializer) -> syntax::NodePtr {
        return std::make_shared<syntax::BindingDeclSyntax>(
                span, token(keyword, keyword == kwLet ? "let" : "var"), named, nullptr,
                std::move(initializer));
    };
    const auto isLiteral = [](const syntax::ExprPtr& expression) {
        auto inner = expression;
        if (inner->kind == syntax::Kind::prefixExpr) {
            const auto prefix = std::static_pointer_cast<syntax::PrefixExprSyntax>(inner);
            if (prefix->op == nullptr || prefix->op->kind != minus) return false;
            inner = prefix->operand;
        }
        return inner->kind == syntax::Kind::literalExpr &&
               std::static_pointer_cast<syntax::LiteralExprSyntax>(inner)->literal->kind ==
                       decimalLiteral;
    };

    std::vector<syntax::NodePtr> declarations;
    std::vector<syntax::NodePtr> loopBody;
    syntax::ExprPtr condition;
    if (!isRange) {
        const auto sequence = hidden("");
        const auto index = hidden("i");
        declarations.push_back(declare(kwLet, token(identifier, sequence), std::move(lower)));
        declarations.push_back(declare(kwVar, token(identifier, index),
                std::make_shared<syntax::PrefixExprSyntax>(span, token(minus, "-"), number_(1))));
        condition = binary(less, "<", binary(plus, "+", name(index), number_(1)),
                std::make_shared<syntax::MemberExprSyntax>(
                        span, name(sequence), token(identifier, "count")));
        loopBody.push_back(assign(plusEqual, "+=", index, number_(1)));
        if (variable != nullptr) {
            loopBody.push_back(declare(kwLet, variable,
                    std::make_shared<syntax::SubscriptExprSyntax>(span, name(sequence), name(index))));
        }
    } else {
        const auto next = hidden("next");
        const auto end = hidden("end");
        // A bare integer literal on one side takes the other side's type.
        if (isLiteral(lower) && !isLiteral(upper)) {
            declarations.push_back(declare(kwVar, token(identifier, end), std::move(upper)));
            declarations.push_back(declare(kwVar, token(identifier, next), name(end)));
            declarations.push_back(assign(equal, "=", next, std::move(lower)));
        } else {
            declarations.push_back(declare(kwVar, token(identifier, next), std::move(lower)));
            declarations.push_back(declare(kwVar, token(identifier, end), name(next)));
            declarations.push_back(assign(equal, "=", end, std::move(upper)));
        }
        if (!inclusive) {
            condition = binary(less, "<", name(next), name(end));
            if (variable != nullptr) {
                loopBody.push_back(declare(kwLet, variable, name(next)));
            }
            loopBody.push_back(assign(plusEqual, "+=", next, number_(1)));
        } else {
            const auto more = hidden("more");
            declarations.push_back(declare(kwVar, token(identifier, more),
                    binary(lessEqual, "<=", name(next), name(end))));
            condition = name(more);
            if (variable != nullptr) {
                loopBody.push_back(declare(kwLet, variable, name(next)));
            }
            auto finished = std::make_shared<syntax::BlockExprSyntax>(
                    span, std::vector<syntax::NodePtr> {assign(equal, "=", more,
                            std::make_shared<syntax::LiteralExprSyntax>(
                                    span, token(booleanLiteral, "false")))});
            auto advance = std::make_shared<syntax::BlockExprSyntax>(
                    span, std::vector<syntax::NodePtr> {assign(plusEqual, "+=", next, number_(1))});
            loopBody.push_back(std::make_shared<syntax::IfExprSyntax>(
                    span, binary(equalEqual, "==", name(next), name(end)),
                    std::move(finished), std::move(advance)));
        }
    }
    for (auto& item : body->items) loopBody.push_back(std::move(item));
    auto block = std::make_shared<syntax::BlockExprSyntax>(body->span, std::move(loopBody));
    for (auto& declaration : declarations) pendingItems.push_back(std::move(declaration));
    return std::make_shared<syntax::WhileStmtSyntax>(
            spanFrom(start), std::move(condition), std::move(block));
}

syntax::ExprPtr Parser::parseExpression() {
    if (cursor.at(kwReturn)) {
        return parseReturnExpr();
    }
    return parsePrecedence(1);
}

syntax::ExprPtr Parser::parsePrecedence(int minimumBindingPower) {
    NestingScope nestingScope(*this);
    if (!nestingScope.ok()) return std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
    auto left = parseCastExpr();
    if (left == nullptr) return nullptr;

    int consumedNonAssociativePower = 0;
    while (!cursor.atEnd() && !cursor.peek()->startsLine) {
        // Two adjacent `>` tokens form a right shift in expression position.
        const bool shiftRightPair = cursor.at(greater) && cursor.at(greater, 1) &&
                !cursor.peek(1)->startsLine &&
                spanEnd(tokenSpan(cursor.peek())) == cursor.peek(1)->span.offset;
        const TokenKind infixKind = shiftRightPair ? shiftRight : cursor.peek()->kind;
        if (!isInfix(infixKind)) break;
        const InfixInfo info = infixInfo(infixKind);
        if (info.bindingPower < minimumBindingPower) break;

        if (info.nonAssociative && consumedNonAssociativePower == info.bindingPower) {
            report(DiagnosticId::chainedComparison,
                   tokenSpan(cursor.peek()),
                   "comparison and equality operators do not chain");
        }
        if (info.nonAssociative) consumedNonAssociativePower = info.bindingPower;

        auto op = cursor.advance();
        if (shiftRightPair) {
            const auto second = cursor.advance();
            op = std::make_shared<Token>(
                    shiftRight, ">>", coveringSpan(tokenSpan(op), tokenSpan(second)),
                    op->lineNumber, op->columnAt, false);
        }
        syntax::ExprPtr right;
        if (info.assignment) {
            right = parseExpression();
        } else if (op->kind == questionQuestion && cursor.at(kwReturn)) {
            right = parseReturnExpr();
        } else if (op->kind == questionQuestion && (cursor.at(kwBreak) || cursor.at(kwContinue))) {
            const auto kw = cursor.advance();
            report(DiagnosticId::expectedExpression,
                   tokenSpan(kw),
                   "'" + kw->rawValue + "' is a statement and cannot be the right operand of '??'; use 'if' or 'match'");
            right = std::make_shared<syntax::ErrorExprSyntax>(tokenSpan(kw));
        } else {
            const int rightBindingPower = info.rightAssociative
                    ? info.bindingPower
                    : info.bindingPower + 1;
            right = parsePrecedence(rightBindingPower);
        }
        if (right == nullptr) {
            reportExpected(DiagnosticId::expectedExpression,
                           "an expression after " + quotedToken(op));
            right = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }

        if (!nestingScope.grow()) return left;
        const SourceSpan span = coveringSpan(left->span, right->span);
        if (info.assignment) {
            if (!isAssignmentTarget(left)) {
                report(DiagnosticId::invalidAssignmentTarget,
                       left->span,
                       "the left side of assignment is not a writable syntax path");
            }
            left = std::make_shared<syntax::AssignmentExprSyntax>(
                    span, std::move(op), std::move(left), std::move(right));
        } else {
            left = std::make_shared<syntax::BinaryExprSyntax>(
                    span, std::move(op), std::move(left), std::move(right));
        }
    }
    return left;
}

// `x as T` converts with a range check; `x as? T` returns a Result instead of
// trapping; `x &as T` truncates. Casts bind tighter
// than binary operators and looser than prefix operators, and the target is a
// plain type name so a following `<` is a comparison, not generic arguments.
syntax::ExprPtr Parser::parseCastExpr() {
    NestingScope nestingScope(*this, false);
    auto expression = parsePrefixExpr();
    if (expression == nullptr) return nullptr;

    while (!cursor.atEnd() && !cursor.peek()->startsLine) {
        const bool wrapping = cursor.at(ampersand) && cursor.at(kwAs, 1) &&
                !cursor.peek(1)->startsLine &&
                spanEnd(tokenSpan(cursor.peek())) == cursor.peek(1)->span.offset;
        if (!wrapping && !cursor.at(kwAs)) break;

        auto op = cursor.advance();
        if (wrapping) {
            const auto keyword = cursor.advance();
            op = std::make_shared<Token>(
                    kwAs, "&as", coveringSpan(tokenSpan(op), tokenSpan(keyword)),
                    op->lineNumber, op->columnAt, false);
        } else if (cursor.at(question) && !cursor.peek()->startsLine &&
                   spanEnd(tokenSpan(op)) == cursor.peek()->span.offset) {
            // `as?` converts to a Result instead of trapping.
            const auto mark = cursor.advance();
            op = std::make_shared<Token>(
                    kwAs, "as?", coveringSpan(tokenSpan(op), tokenSpan(mark)),
                    op->lineNumber, op->columnAt, false);
        }
        auto name = expect(identifier, "a type name after 'as'");
        auto target = std::make_shared<syntax::NominalTypeSyntax>(
                tokenSpan(name), name, std::vector<syntax::TypePtr> {});
        const SourceSpan span = coveringSpan(expression->span, tokenSpan(name));
        auto cast = std::make_shared<syntax::PrefixExprSyntax>(
                span, std::move(op), std::move(expression));
        cast->castTarget = std::move(target);
        expression = std::move(cast);
        if (!nestingScope.grow()) return expression;
    }
    return expression;
}

syntax::ExprPtr Parser::parsePrefixExpr() {
    const size_t start = cursor.position();
    NestingScope nestingScope(*this, false);
    if (cursor.at(minus) || cursor.at(bang) || cursor.at(tilde)) {
        // Only a prefix operator nests; an operand without one is the postfix expression itself.
        if (!nestingScope.grow()) return std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        auto op = cursor.advance();
        auto operand = parsePrefixExpr();
        if (operand == nullptr) {
            reportExpected(DiagnosticId::expectedExpression,
                           "an operand after " + quotedToken(op));
            operand = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
        return std::make_shared<syntax::PrefixExprSyntax>(
                spanFrom(start), std::move(op), std::move(operand));
    }
    if (cursor.at(ampersand) || cursor.at(kwConsume)) {
        auto marker = cursor.advance();
        auto operand = parsePostfixExpr();
        if (operand == nullptr) {
                reportExpected(
                    DiagnosticId::expectedExpression,
                    marker->kind == kwConsume
                        ? "an owned expression after 'consume'"
                        : "an access path after '&'");
            operand = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
        return std::make_shared<syntax::AccessExprSyntax>(
                spanFrom(start), std::move(marker), std::move(operand));
    }
    return parsePostfixExpr();
}

syntax::ExprPtr Parser::parsePostfixExpr() {
    auto expression = parsePrimaryExpr();
    if (expression == nullptr) return nullptr;

    NestingScope nestingScope(*this, false);
    while (!cursor.atEnd() && !cursor.peek()->startsLine) {
        // Every wrapper below is one level deeper than `expression`.
        if (!nestingScope.grow()) break;
        if (cursor.eat(dot) != nullptr) {
            auto member = expect(identifier, "a member name after '.'");
            expression = std::make_shared<syntax::MemberExprSyntax>(
                    coveringSpan(expression->span, tokenSpan(member)),
                    std::move(expression),
                    std::move(member));
            continue;
        }

        if (atIntrinsicTypeArguments(expression)) {
            auto typeArguments = parseIntrinsicTypeArguments();
            auto arguments = cursor.at(leftParen) ? parseArgumentClause()
                    : std::vector<syntax::CallArgumentSyntax::Ptr> {};
            auto call = std::make_shared<syntax::CallExprSyntax>(
                    coveringSpan(expression->span, tokenSpan(cursor.previous())),
                    std::move(expression),
                    std::move(arguments));
            call->typeArguments = std::move(typeArguments);
            expression = std::move(call);
            continue;
        }

        if (cursor.at(leftParen)) {
            auto arguments = parseArgumentClause();
            syntax::BlockExprSyntax::Ptr trailingBlock;
            if (allowTrailingBlock && cursor.at(leftCurly) && !cursor.peek()->startsLine) {
                trailingBlock = parseBlock();
            }
            expression = std::make_shared<syntax::CallExprSyntax>(
                    coveringSpan(expression->span, tokenSpan(cursor.previous())),
                    std::move(expression),
                    std::move(arguments),
                    std::move(trailingBlock));
            continue;
        }

        if (allowTrailingBlock && cursor.at(leftCurly) && !cursor.peek()->startsLine &&
            (expression->kind == syntax::Kind::nameExpr ||
             expression->kind == syntax::Kind::memberExpr)) {
            auto trailingBlock = parseBlock();
            expression = std::make_shared<syntax::CallExprSyntax>(
                    coveringSpan(expression->span, trailingBlock->span),
                    std::move(expression),
                    std::vector<syntax::CallArgumentSyntax::Ptr> {},
                    std::move(trailingBlock));
            continue;
        }

        if (cursor.eat(leftSquare) != nullptr) {
            DelimiterScope delimiter(activeClosers, rightSquare);
            TrailingBlockScope trailingScope(allowTrailingBlock, true);
            auto index = parseExpression();
            if (index == nullptr) {
                reportExpected(DiagnosticId::expectedExpression, "a subscript index");
                index = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
            }
            auto close = expect(rightSquare, "']' to close the subscript");
            expression = std::make_shared<syntax::SubscriptExprSyntax>(
                    coveringSpan(expression->span, tokenSpan(close)),
                    std::move(expression),
                    std::move(index));
            continue;
        }
        if (auto questionToken = cursor.eat(question)) {
            expression = std::make_shared<syntax::PropagateExprSyntax>(
                    coveringSpan(expression->span, tokenSpan(questionToken)),
                    std::move(expression));
            continue;
        }
        break;
    }
    return expression;
}

// `joyeer_intrinsic_size_of<T>(` and the other layout intrinsics (spec 20.12.5): a type-argument list
// follows only these names, and only in a unit the toolchain authorized.
bool Parser::atIntrinsicTypeArguments(const syntax::ExprPtr& callee) const {
    if (!intrinsicTypeArguments || !cursor.at(less) || callee->kind != syntax::Kind::nameExpr) return false;
    const auto& name = std::static_pointer_cast<syntax::NameExprSyntax>(callee)->name->rawValue;
    return intrinsic::isLayoutIntrinsic(name);
}

std::vector<syntax::TypePtr> Parser::parseIntrinsicTypeArguments() {
    std::vector<syntax::TypePtr> arguments;
    cursor.advance();
    DelimiterScope delimiter(activeClosers, greater);
    while (!cursor.at(greater) && !cursor.atEnd()) {
        const size_t before = cursor.position();
        arguments.push_back(parseType());
        if (cursor.position() == before) cursor.advance();
        if (cursor.eat(comma) == nullptr) break;
    }
    expect(greater, "'>' to close the type arguments");
    if (!cursor.at(leftParen)) reportExpected(DiagnosticId::expectedToken, "'(' after the type arguments");
    return arguments;
}

syntax::ExprPtr Parser::parsePrimaryExpr() {
    const size_t start = cursor.position();
    if (isLiteral(cursor.peek()->kind)) {
        auto literal = cursor.advance();
        return std::make_shared<syntax::LiteralExprSyntax>(tokenSpan(literal), std::move(literal));
    }
    if (cursor.at(stringInterpolationStart)) {
        return parseStringInterpolation();
    }
    if (cursor.at(identifier) || cursor.at(kwSelf)) {
        auto name = cursor.advance();
        return std::make_shared<syntax::NameExprSyntax>(tokenSpan(name), std::move(name));
    }
    if (cursor.at(leftParen)) return parseParenthesizedExpr();
    if (cursor.at(leftSquare)) return parseArrayOrDictionaryExpr();
    if (cursor.at(kwIf)) return parseIfExpr();
    if (cursor.at(kwMatch)) return parseMatchExpr();

    if (cursor.eat(dot) != nullptr) {
        auto name = expect(identifier, "an enum case name after '.'");
        bool hasPayloadClause = false;
        std::vector<syntax::CallArgumentSyntax::Ptr> arguments;
        if (cursor.at(leftParen)) {
            hasPayloadClause = true;
            arguments = parseArgumentClause();
            if (arguments.empty()) {
                report(DiagnosticId::missingListElement,
                       tokenSpan(cursor.previous()),
                       "a contextual enum payload clause cannot be empty");
            }
        }
        return std::make_shared<syntax::ContextualCaseExprSyntax>(
                spanFrom(start),
                std::move(name),
                hasPayloadClause,
                std::move(arguments));
    }

    return nullptr;
}

syntax::ExprPtr Parser::parseStringInterpolation() {
    const size_t start = cursor.position();
    // `parseExpression()` counts one nesting level for each `\(...)` via `parsePrecedence`.
    TrailingBlockScope trailingScope(allowTrailingBlock, true);
    std::vector<std::string> segments;
    std::vector<syntax::ExprPtr> expressions;
    auto open = cursor.advance(); // stringInterpolationStart
    segments.push_back(open->rawValue);

    while (!cursor.atEnd()) {
        auto expr = parseExpression();
        if (expr == nullptr) {
            reportExpected(DiagnosticId::expectedExpression, "an expression inside string interpolation");
            expr = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
        expressions.push_back(std::move(expr));

        if (!cursor.at(stringInterpolationMiddle) && !cursor.at(stringInterpolationEnd)) {
            reportExpected(DiagnosticId::expectedToken, "')' to close string interpolation");
            size_t nestedInterpDepth = 0;
            while (!cursor.atEnd()) {
                if (cursor.at(stringInterpolationStart)) {
                    ++nestedInterpDepth;
                    cursor.advance();
                    continue;
                }
                if (cursor.at(stringInterpolationEnd)) {
                    if (nestedInterpDepth == 0) break;
                    --nestedInterpDepth;
                    cursor.advance();
                    continue;
                }
                if (cursor.at(stringInterpolationMiddle) && nestedInterpDepth == 0) break;
                if (nestedInterpDepth == 0 && cursor.peek()->startsLine && isTopLevelStart(cursor.peek())) break;
                cursor.advance();
            }
        }
        if (cursor.at(stringInterpolationMiddle)) {
            auto mid = cursor.advance();
            segments.push_back(mid->rawValue);
            continue;
        }
        if (cursor.at(stringInterpolationEnd)) {
            auto close = cursor.advance();
            segments.push_back(close->rawValue);
            break;
        }
        break;
    }

    return std::make_shared<syntax::StringInterpolationExprSyntax>(
            spanFrom(start), std::move(segments), std::move(expressions));
}

syntax::ExprPtr Parser::parseParenthesizedExpr() {
    const size_t start = cursor.position();
    cursor.advance();
    DelimiterScope delimiter(activeClosers, rightParen);
    TrailingBlockScope trailingScope(allowTrailingBlock, true);
    if (cursor.eat(rightParen) != nullptr) {
        return std::make_shared<syntax::UnitExprSyntax>(spanFrom(start));
    }
    auto expression = parseExpression();
    if (expression == nullptr) {
        reportExpected(DiagnosticId::expectedExpression, "an expression inside parentheses");
        expression = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
    }
    expect(rightParen, "')' to close the parenthesized expression");
    return std::make_shared<syntax::ParenthesizedExprSyntax>(
            spanFrom(start), std::move(expression));
}

syntax::ExprPtr Parser::parseArrayOrDictionaryExpr() {
    const size_t start = cursor.position();
    cursor.advance();
    DelimiterScope delimiter(activeClosers, rightSquare);
    TrailingBlockScope trailingScope(allowTrailingBlock, true);

    if (cursor.eat(colon) != nullptr) {
        expect(rightSquare, "']' to close the empty dictionary");
        return std::make_shared<syntax::DictionaryExprSyntax>(
                spanFrom(start), std::vector<syntax::DictionaryEntrySyntax::Ptr> {});
    }
    if (cursor.eat(rightSquare) != nullptr) {
        return std::make_shared<syntax::ArrayExprSyntax>(
                spanFrom(start), std::vector<syntax::ExprPtr> {});
    }

    auto first = parseExpression();
    if (first == nullptr) {
        reportExpected(DiagnosticId::expectedExpression, "an array element or dictionary key");
        first = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
    }

    if (cursor.eat(colon) != nullptr) {
        std::vector<syntax::DictionaryEntrySyntax::Ptr> entries;
        auto value = parseExpression();
        if (value == nullptr) {
            reportExpected(DiagnosticId::expectedExpression, "a dictionary value");
            value = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
        entries.push_back(std::make_shared<syntax::DictionaryEntrySyntax>(
                coveringSpan(first->span, value->span), std::move(first), std::move(value)));

        while (cursor.eat(comma) != nullptr) {
            if (cursor.at(rightSquare)) break;
            auto key = parseExpression();
            if (key == nullptr) {
                reportExpected(DiagnosticId::expectedExpression, "a dictionary key");
                key = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
            }
            expect(colon, "':' between a dictionary key and value");
            auto itemValue = parseExpression();
            if (itemValue == nullptr) {
                reportExpected(DiagnosticId::expectedExpression, "a dictionary value");
                itemValue = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
            }
            entries.push_back(std::make_shared<syntax::DictionaryEntrySyntax>(
                    coveringSpan(key->span, itemValue->span),
                    std::move(key),
                    std::move(itemValue)));
        }
        expect(rightSquare, "']' to close the dictionary literal");
        return std::make_shared<syntax::DictionaryExprSyntax>(
                spanFrom(start), std::move(entries));
    }

    std::vector<syntax::ExprPtr> elements;
    elements.push_back(std::move(first));
    while (cursor.eat(comma) != nullptr) {
        if (cursor.at(rightSquare)) break;
        auto element = parseExpression();
        if (element == nullptr) {
            reportExpected(DiagnosticId::expectedExpression, "an array element");
            element = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
        if (cursor.at(colon)) {
            report(DiagnosticId::unexpectedToken,
                   tokenSpan(cursor.peek()),
                   "array and dictionary entries cannot be mixed in one literal");
            cursor.advance();
            parseExpression();
        }
        elements.push_back(std::move(element));
    }
    expect(rightSquare, "']' to close the array literal");
    return std::make_shared<syntax::ArrayExprSyntax>(spanFrom(start), std::move(elements));
}

syntax::IfExprSyntax::Ptr Parser::parseIfExpr() {
    const size_t start = cursor.position();
    cursor.advance();
    syntax::ExprPtr condition;
    {
        TrailingBlockScope trailingScope(allowTrailingBlock, false);
        condition = parseExpression();
    }
    if (condition == nullptr) {
        reportExpected(DiagnosticId::expectedExpression, "an if condition");
        condition = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
    }
    auto thenBranch = parseBlock();

    syntax::ExprPtr elseBranch;
    if (cursor.eat(kwElse) != nullptr) {
        if (cursor.at(kwIf)) {
            elseBranch = parseIfExpr();
        } else {
            elseBranch = parseBlock();
        }
    }

    return std::make_shared<syntax::IfExprSyntax>(
            spanFrom(start),
            std::move(condition),
            std::move(thenBranch),
            std::move(elseBranch));
}

syntax::ReturnExprSyntax::Ptr Parser::parseReturnExpr() {
    const size_t start = cursor.position();
    cursor.advance();
    syntax::ExprPtr value;
    if (shouldParseReturnValue()) {
        value = parseExpression();
        if (value == nullptr) {
            reportExpected(DiagnosticId::expectedExpression, "a return value");
            value = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
        }
    }
    return std::make_shared<syntax::ReturnExprSyntax>(spanFrom(start), std::move(value));
}

syntax::MatchExprSyntax::Ptr Parser::parseMatchExpr() {
    const size_t start = cursor.position();
    cursor.advance();
    syntax::ExprPtr scrutinee;
    {
        TrailingBlockScope trailingScope(allowTrailingBlock, false);
        scrutinee = parseExpression();
    }
    if (scrutinee == nullptr) {
        reportExpected(DiagnosticId::expectedExpression, "a match scrutinee");
        scrutinee = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
    }
    if (cursor.eat(leftCurly) == nullptr) {
        reportExpected(DiagnosticId::expectedBlock, "'{' to begin match arms");
        return std::make_shared<syntax::MatchExprSyntax>(
                spanFrom(start),
                std::move(scrutinee),
                std::vector<syntax::MatchArmSyntax::Ptr> {});
    }
    DelimiterScope delimiter(activeClosers, rightCurly);
    TrailingBlockScope trailingScope(allowTrailingBlock, true);

    std::vector<syntax::MatchArmSyntax::Ptr> arms;
    if (cursor.at(rightCurly)) {
        report(DiagnosticId::missingListElement,
               insertionSpan(),
               "a match expression must contain at least one arm");
    }
    while (!cursor.at(rightCurly) && !cursor.atEnd()) {
        if (cursor.peek()->startsLine &&
            (cursor.at(kwLet) || cursor.at(kwVar) || cursor.at(kwWhile) ||
             cursor.at(kwReturn) || cursor.at(kwIf) || cursor.at(kwMatch))) {
            break;
        }
        const size_t before = cursor.position();
        arms.push_back(parseMatchArm());
        if (cursor.position() == before) {
            cursor.advance();
        }
    }
    expect(rightCurly, "'}' to close the match expression");
    return std::make_shared<syntax::MatchExprSyntax>(
            spanFrom(start), std::move(scrutinee), std::move(arms));
}

syntax::CallArgumentSyntax::Ptr Parser::parseCallArgument() {
    const size_t start = cursor.position();
    Token::Ptr label;
    if (cursor.at(identifier) && cursor.at(colon, 1)) {
        label = cursor.advance();
        cursor.advance();
    }
    Token::Ptr accessMarker;
    if (cursor.at(ampersand) || cursor.at(kwConsume)) {
        accessMarker = cursor.advance();
    }
    auto value = parseExpression();
    if (value == nullptr) {
        reportExpected(DiagnosticId::expectedExpression, "a call argument value");
        value = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
    }
    return std::make_shared<syntax::CallArgumentSyntax>(
            spanFrom(start), std::move(label), std::move(accessMarker), std::move(value));
}

std::vector<syntax::CallArgumentSyntax::Ptr> Parser::parseArgumentClause() {
    cursor.advance();
    DelimiterScope delimiter(activeClosers, rightParen);
    TrailingBlockScope trailingScope(allowTrailingBlock, true);
    std::vector<syntax::CallArgumentSyntax::Ptr> arguments;
    if (cursor.eat(rightParen) != nullptr) {
        return arguments;
    }

    while (!cursor.at(rightParen) && !cursor.atEnd()) {
        const size_t before = cursor.position();
        arguments.push_back(parseCallArgument());
        if (cursor.position() == before) cursor.advance();

        if (cursor.eat(comma) != nullptr) {
            if (cursor.at(rightParen)) break;
            continue;
        }
        if (cursor.at(rightParen) || cursor.atEnd()) break;
        reportMissingComma("expected ',' between arguments");
        synchronizeList(rightParen);
        if (cursor.eat(comma) == nullptr) break;
    }
    expect(rightParen, "')' to close the argument clause");
    return arguments;
}

syntax::PatternPtr Parser::parsePattern() {
    NestingScope nestingScope(*this);
    if (!nestingScope.ok()) return std::make_shared<syntax::WildcardPatternSyntax>(insertionSpan(), nullptr);
    if (cursor.at(leftParen) && cursor.at(rightParen, 1)) {
        const size_t start = cursor.position();
        cursor.advance();
        cursor.advance();
        return std::make_shared<syntax::UnitPatternSyntax>(spanFrom(start));
    }
    if (cursor.at(wildcard)) {
        auto token = cursor.advance();
        return std::make_shared<syntax::WildcardPatternSyntax>(tokenSpan(token), std::move(token));
    }
    if (isLiteral(cursor.peek()->kind)) {
        auto literal = cursor.advance();
        return std::make_shared<syntax::LiteralPatternSyntax>(tokenSpan(literal), std::move(literal));
    }
    if (cursor.at(stringInterpolationStart)) {
        const auto interp = parseStringInterpolation();
        report(DiagnosticId::expectedPattern, interp->span,
               "string interpolation is not allowed in a pattern");
        return std::make_shared<syntax::ErrorPatternSyntax>(interp->span);
    }
    if (cursor.at(dot) || (cursor.at(identifier) && cursor.at(dot, 1))) {
        return parseEnumCasePattern();
    }
    if (cursor.at(identifier)) {
        auto name = cursor.advance();
        return std::make_shared<syntax::BindingPatternSyntax>(tokenSpan(name), std::move(name));
    }

    reportExpected(DiagnosticId::expectedPattern, "a match pattern");
    const size_t start = cursor.position();
    if (!cursor.at(fatArrow) && !cursor.atEnd()) cursor.advance();
    return std::make_shared<syntax::ErrorPatternSyntax>(spanFrom(start));
}

syntax::EnumCasePatternSyntax::Ptr Parser::parseEnumCasePattern() {
    const size_t start = cursor.position();
    Token::Ptr qualifier;
    if (cursor.at(identifier)) {
        qualifier = cursor.advance();
    }
    expect(dot, "'.' in an enum case pattern");
    auto name = expect(identifier, "an enum case name");
    while (qualifier != nullptr && name != nullptr && cursor.eat(dot) != nullptr) {
        qualifier = std::make_shared<Token>(*qualifier);
        qualifier->rawValue += "." + name->rawValue;
        qualifier->span = coveringSpan(qualifier->span, name->span);
        name = expect(identifier, "an enum case name");
    }

    const bool hasPayloadClause = cursor.eat(leftParen) != nullptr;
    std::vector<syntax::PatternArgumentSyntax::Ptr> arguments;
    if (hasPayloadClause) {
        DelimiterScope delimiter(activeClosers, rightParen);
        if (cursor.at(rightParen)) {
            report(DiagnosticId::missingListElement,
                   insertionSpan(),
                   "an enum pattern payload clause cannot be empty");
        } else {
            while (!cursor.at(rightParen) && !cursor.atEnd()) {
                const size_t before = cursor.position();
                arguments.push_back(parsePatternArgument());
                if (cursor.position() == before) cursor.advance();
                if (cursor.eat(comma) != nullptr) {
                    if (cursor.at(rightParen)) break;
                    continue;
                }
                if (cursor.at(rightParen) || cursor.atEnd()) break;
                reportMissingComma("expected ',' between enum payload patterns");
                synchronizeList(rightParen);
                if (cursor.eat(comma) == nullptr) break;
            }
        }
        expect(rightParen, "')' to close the enum case pattern");
    }

    return std::make_shared<syntax::EnumCasePatternSyntax>(
            spanFrom(start),
            std::move(qualifier),
            std::move(name),
            hasPayloadClause,
            std::move(arguments));
}

syntax::PatternArgumentSyntax::Ptr Parser::parsePatternArgument() {
    const size_t start = cursor.position();
    Token::Ptr label;
    if (cursor.at(identifier) && cursor.at(colon, 1)) {
        label = cursor.advance();
        cursor.advance();
    }
    auto pattern = parsePattern();
    return std::make_shared<syntax::PatternArgumentSyntax>(
            spanFrom(start), std::move(label), std::move(pattern));
}

syntax::MatchArmSyntax::Ptr Parser::parseMatchArm() {
    const size_t start = cursor.position();
    auto pattern = parsePattern();
    expect(fatArrow, "'=>' after the match pattern");

    syntax::ExprPtr body;
    if (cursor.at(leftCurly)) {
        body = parseBlock();
    } else {
        body = parseExpression();
    }
    if (body == nullptr) {
        reportExpected(DiagnosticId::expectedExpression, "a match arm body");
        body = std::make_shared<syntax::ErrorExprSyntax>(insertionSpan());
    }

    if (cursor.eat(comma) == nullptr &&
        !cursor.at(rightCurly) && !cursor.atEnd() &&
        !cursor.peek()->startsLine) {
        reportMissingComma("expected ',' or a newline after the match arm");
        synchronizeMatchArm();
        cursor.eat(comma);
    }

    return std::make_shared<syntax::MatchArmSyntax>(
            spanFrom(start), std::move(pattern), std::move(body));
}

bool Parser::isLiteral(TokenKind kind) const {
    return kind == decimalLiteral || kind == floatLiteral || kind == stringLiteral ||
           kind == byteLiteral || kind == booleanLiteral || kind == nilLiteral;
}

bool Parser::isExpressionStart(const Token::Ptr& token) const {
    return token != nullptr &&
           (isLiteral(token->kind) || token->kind == stringInterpolationStart ||
            token->kind == identifier ||
            token->kind == kwSelf ||
            token->kind == leftParen || token->kind == leftSquare ||
            token->kind == dot || token->kind == kwIf ||
            token->kind == kwMatch || token->kind == kwReturn ||
            token->kind == minus || token->kind == bang ||
            token->kind == tilde || token->kind == ampersand ||
            token->kind == kwConsume);
}

bool Parser::isTopLevelStart(const Token::Ptr& token) const {
    if (token == nullptr) return false;
    return token->kind == kwLet || token->kind == kwVar ||
           token->kind == kwFunc || token->kind == kwStruct ||
           token->kind == kwEnum || token->kind == kwImport ||
           token->kind == kwExtension ||
           token->kind == kwProtocol ||
           token->kind == atSign || isVisibility(token->kind);
}

bool Parser::isBlockItemStart(const Token::Ptr& token) const {
    return token != nullptr &&
           (token->kind == kwLet || token->kind == kwVar ||
            token->kind == kwWhile || token->kind == kwFor || token->kind == kwBreak ||
            token->kind == kwContinue || isExpressionStart(token));
}

bool Parser::isAssignmentTarget(const syntax::ExprPtr& expression) const {
    if (expression == nullptr) return false;
    switch (expression->kind) {
        case syntax::Kind::nameExpr:
        case syntax::Kind::memberExpr:
        case syntax::Kind::subscriptExpr:
            return true;
        case syntax::Kind::accessExpr:
            return isAssignmentTarget(
                    std::static_pointer_cast<syntax::AccessExprSyntax>(expression)->operand);
        default:
            return false;
    }
}

bool Parser::shouldParseReturnValue() const {
    if (cursor.atEnd() || cursor.at(rightCurly) || cursor.at(comma)) return false;
    return !cursor.peek()->startsLine && isExpressionStart(cursor.peek());
}

Parser::InfixInfo Parser::infixInfo(TokenKind kind) const {
    switch (kind) {
        case equal:
        case plusEqual:
        case minusEqual:
        case multiplyEqual:
        case divideEqual:
        case percentEqual:
        case ampersandEqual:
        case pipeEqual:
        case caretEqual:
        case shiftLeftEqual:
        case shiftRightEqual: return {1, true, false, true};
        case questionQuestion: return {2, true, false, false};
        case orOr: return {3, false, false, false};
        case andAnd: return {4, false, false, false};
        case equalEqual:
        case notEqual: return {5, false, true, false};
        case less:
        case lessEqual:
        case greater:
        case greaterEqual: return {6, false, true, false};
        case verticalBar: return {7, false, false, false};
        case caret: return {8, false, false, false};
        case ampersand: return {9, false, false, false};
        case shiftLeft:
        case shiftRight: return {10, false, false, false};
        case plus:
        case minus: return {11, false, false, false};
        case multiply:
        case divide:
        case percentage: return {12, false, false, false};
        default: return {0, false, false, false};
    }
}

bool Parser::isInfix(TokenKind kind) const {
    return infixInfo(kind).bindingPower != 0;
}

Token::Ptr Parser::expect(TokenKind kind, const std::string& spelling) {
    if (auto token = cursor.eat(kind)) {
        return token;
    }
    reportExpected(DiagnosticId::expectedToken, spelling);
    addExpectedTokenFixIt(kind);
    return synthetic(kind);
}

Token::Ptr Parser::synthetic(TokenKind kind) const {
    const auto current = cursor.peek();
    return std::make_shared<Token>(
            kind,
            "",
            insertionSpan(),
            current->lineNumber,
            current->columnAt,
            current->startsLine);
}

void Parser::report(DiagnosticId id, SourceSpan span, std::string message) {
    if (nestingExceeded) return;
    diagnostics.push_back(Diagnostic { id, span, std::move(message) });
}

Parser::NestingScope::NestingScope(Parser& parser, bool countSelf): parser(parser) {
    if (countSelf) grow();
}

Parser::NestingScope::~NestingScope() {
    parser.nesting -= depth;
}

bool Parser::NestingScope::grow() {
    ++parser.nesting;
    ++depth;
    if (parser.nesting > maximumNesting && !parser.nestingExceeded) {
        parser.report(DiagnosticId::nestingTooDeep, parser.tokenSpan(parser.cursor.peek()),
                      "the syntax nests deeper than " + std::to_string(maximumNesting) + " levels");
        parser.nestingExceeded = true;
        while (!parser.cursor.atEnd()) parser.cursor.advance();
    }
    return !parser.nestingExceeded;
}

bool Parser::NestingScope::ok() const {
    return !parser.nestingExceeded;
}

void Parser::addExpectedTokenFixIt(TokenKind kind) {
    const auto spelling = canonicalTokenSpelling(kind);
    if (!spelling.has_value() || diagnostics.empty() || nestingExceeded) return;
    if (tryAddExpectedTokenReplacementFixIt(kind)) return;
    const auto insertion = insertionSpan();
    auto& diagnostic = diagnostics.back();
    diagnostic.help = cursor.atEnd()
            ? "insert '" + *spelling + "' at end of file"
            : "insert '" + *spelling + "' before this token";
    diagnostic.fixIt = DiagnosticFixIt { insertion.offset, 0, *spelling };
}

bool Parser::tryAddExpectedTokenReplacementFixIt(TokenKind kind) {
    if (diagnostics.empty() || nestingExceeded || cursor.atEnd()) return false;

    const auto current = cursor.peek();
    SourceSpan replacementSpan;
    std::string actualSpelling;
    const auto expectedSpelling = canonicalTokenSpelling(kind);
    if (!expectedSpelling.has_value()) return false;

    if (kind == fatArrow && current->kind == equal) {
        replacementSpan = tokenSpan(current);
        actualSpelling = "=";
    } else if (kind == fatArrow && current->kind == minus && cursor.at(greater, 1)) {
        const auto next = cursor.peek(1);
        if (spanEnd(tokenSpan(current)) != next->span.offset) return false;
        replacementSpan = coveringSpan(tokenSpan(current), tokenSpan(next));
        actualSpelling = "->";
    } else if (isBracketCloser(kind) && isBracketCloser(current->kind) &&
               current->kind != kind && !activeClosers.empty() &&
               activeClosers.back() == kind) {
        const auto outerEnd = activeClosers.end() - 1;
        if (std::find(activeClosers.begin(), outerEnd, current->kind) != outerEnd) {
            return false;
        }
        replacementSpan = tokenSpan(current);
        actualSpelling = canonicalTokenSpelling(current->kind).value_or(current->rawValue);
    } else {
        return false;
    }

    auto& diagnostic = diagnostics.back();
    diagnostic.help = "replace '" + actualSpelling + "' with '" +
            *expectedSpelling + "'";
    diagnostic.fixIt = DiagnosticFixIt {
        replacementSpan.offset,
        replacementSpan.length,
        *expectedSpelling,
    };
    return true;
}

void Parser::addTokenDeletionFixIt(SourceSpan span, std::string help) {
    if (diagnostics.empty() || nestingExceeded || span.length == 0) return;
    auto& diagnostic = diagnostics.back();
    diagnostic.help = std::move(help);
    diagnostic.fixIt = DiagnosticFixIt { span.offset, span.length, "" };
}

void Parser::reportMissingComma(std::string message) {
    report(DiagnosticId::missingComma, insertionSpan(), std::move(message));
    addExpectedTokenFixIt(comma);
}

void Parser::reportExpected(DiagnosticId id, const std::string& expected) {
    const auto token = cursor.peek();
    if (token->kind == endOfFile) {
        report(DiagnosticId::unexpectedEndOfFile,
               insertionSpan(),
               "unexpected end of file; expected " + expected);
    } else {
        report(id,
               tokenSpan(token),
               "expected " + expected + ", found " + quotedToken(token));
    }
}

void Parser::enforceItemBoundary(bool topLevel) {
    if (cursor.atEnd() || cursor.at(rightCurly) || cursor.peek()->startsLine) return;
    report(DiagnosticId::sameLineItems,
           insertionSpan(),
           "adjacent source or block items must begin on separate lines");
    if (topLevel) synchronizeTopLevel();
    else synchronizeBlock();
}

void Parser::synchronizeTopLevel() {
    while (!cursor.atEnd()) {
        if (cursor.peek()->startsLine && isTopLevelStart(cursor.peek())) return;
        cursor.advance();
    }
}

void Parser::synchronizeBlock() {
    while (!cursor.atEnd() && !cursor.at(rightCurly) &&
           !cursor.at(stringInterpolationMiddle) && !cursor.at(stringInterpolationEnd)) {
        if (cursor.peek()->startsLine && isBlockItemStart(cursor.peek())) return;
        cursor.advance();
    }
}

void Parser::synchronizeList(TokenKind closingKind) {
    while (!cursor.atEnd() && !cursor.at(closingKind) && !cursor.at(comma)) {
        if (cursor.at(rightParen) || cursor.at(rightSquare) ||
            cursor.at(rightCurly) || cursor.at(greater) ||
            cursor.at(stringInterpolationMiddle) || cursor.at(stringInterpolationEnd)) {
            return;
        }
        if (cursor.peek()->startsLine &&
            (isTopLevelStart(cursor.peek()) || isBlockItemStart(cursor.peek()))) {
            return;
        }
        cursor.advance();
    }
}

void Parser::synchronizeMatchArm() {
    while (!cursor.atEnd() && !cursor.at(rightCurly) && !cursor.at(comma) &&
           !cursor.at(stringInterpolationMiddle) && !cursor.at(stringInterpolationEnd)) {
        if (cursor.peek()->startsLine &&
            (cursor.at(wildcard) || cursor.at(dot) || cursor.at(identifier) ||
             isLiteral(cursor.peek()->kind))) {
            return;
        }
        cursor.advance();
    }
}

SourceSpan Parser::spanFrom(size_t start) const {
    if (cursor.position() <= start) {
        return SourceSpan { cursor.tokenAt(start)->span.offset, 0,
                            cursor.tokenAt(start)->span.sourceId };
    }
    const auto first = cursor.tokenAt(start);
    const auto last = cursor.previous();
    const uint32_t end = spanEnd(last->span);
    return SourceSpan { first->span.offset, end - first->span.offset, first->span.sourceId };
}

SourceSpan Parser::insertionSpan() const {
    return SourceSpan { cursor.peek()->span.offset, 0, cursor.peek()->span.sourceId };
}

SourceSpan Parser::tokenSpan(const Token::Ptr& token) const {
    return token == nullptr ? insertionSpan() : token->span;
}

} // namespace joyeer::parser
