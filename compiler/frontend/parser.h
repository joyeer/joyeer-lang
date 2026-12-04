#ifndef __joyeer_compiler_parser_h__
#define __joyeer_compiler_parser_h__

#include "syntax.h"
#include "compiler/diagnostics/diagnostic.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace joyeer::parser {

enum class DiagnosticId {
    expectedDeclaration,
    expectedIdentifier,
    expectedType,
    expectedExpression,
    expectedPattern,
    expectedBlock,
    expectedToken,
    unexpectedToken,
    missingComma,
    missingListElement,
    invalidAssignmentTarget,
    chainedComparison,
    sameLineItems,
    unexpectedEndOfFile,
    unsupportedSyntax,
    invalidDeinit,
    labeledFunctionTypeParameter,
    missingFunctionTypeResult,
    parenthesizedType,
    nestingTooDeep,
};

struct Diagnostic {
    DiagnosticId id;
    SourceSpan span;
    std::string message;
    std::optional<std::string> help;
    std::optional<DiagnosticFixIt> fixIt;
};

struct ParseResult {
    syntax::SourceFileSyntax::Ptr root;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] bool succeeded() const {
        return diagnostics.empty();
    }
};

class TokenCursor {
public:
    using Checkpoint = size_t;

    explicit TokenCursor(const std::vector<Token::Ptr>& tokens);

    [[nodiscard]] const Token::Ptr& peek(size_t offset = 0) const;
    [[nodiscard]] const Token::Ptr& previous() const;
    [[nodiscard]] const Token::Ptr& tokenAt(size_t position) const;
    [[nodiscard]] bool at(TokenKind kind, size_t offset = 0) const;
    Token::Ptr eat(TokenKind kind);
    Token::Ptr advance();

    [[nodiscard]] bool atEnd() const;
    [[nodiscard]] size_t position() const;
    [[nodiscard]] Checkpoint checkpoint() const;
    void rewind(Checkpoint checkpoint);

private:
    const std::vector<Token::Ptr>& tokens;
    Token::Ptr fallbackEof;
    size_t index = 0;
};

class Parser {
public:
    // `intrinsicTypeArguments` admits `name<T>(...)` on the layout intrinsics (spec 20.12.5); only a
    // toolchain-authorized unit sets it, and elsewhere `a < b > (c)` stays a comparison.
    explicit Parser(const std::vector<Token::Ptr>& tokens, bool intrinsicTypeArguments = false,
                    bool preludeAnnotations = false);

    ParseResult parse();

private:
    struct InfixInfo {
        int bindingPower;
        bool rightAssociative;
        bool nonAssociative;
        bool assignment;
    };

    // The deepest syntax tree the parser builds (parentheses, types, blocks, patterns and the operands
    // chained by one operator all count). Later stages recurse over the tree, so a deeper one is
    // reported instead of overflowing the compiler's stack.
    static constexpr size_t maximumNesting = 100;

    // Counts one level of nesting for the lifetime of the scope; `grow` counts one more, for a node that
    // wraps the expression built so far. Past the limit it reports once and consumes the rest of the
    // input, so every loop and recursion unwinds and no further diagnostic is added.
    class NestingScope {
    public:
        // `countSelf` is false for a loop that only wraps (`grow`) and adds no level of its own.
        explicit NestingScope(Parser& parser, bool countSelf = true);
        ~NestingScope();
        NestingScope(const NestingScope&) = delete;
        NestingScope& operator=(const NestingScope&) = delete;
        bool grow();
        [[nodiscard]] bool ok() const;

    private:
        Parser& parser;
        size_t depth = 0;
    };

    syntax::NodePtr parseTopLevelItem();
    syntax::AttributeSyntax parseAttribute();
    // Annotations are valid only on top-level functions. Consumes and reports
    // any that precede a struct, enum, or extension member.
    bool rejectMemberAnnotations();
    syntax::BindingDeclSyntax::Ptr parseBindingDecl(bool requireType);
    syntax::FunctionDeclSyntax::Ptr parseFunctionDecl(bool hasAttributes = false);
    syntax::FunctionDeclSyntax::Ptr parseMethodDecl();
    // `deinit() { ... }` (spec 3.7.1). Reports invalidDeinit for a modifier, a parameter
    // or a return type, and still returns the declaration so later stages see one.
    // The caller decides whether a deinit is allowed where it appears.
    syntax::FunctionDeclSyntax::Ptr parseDeinitDecl();
    syntax::ParameterDeclSyntax::Ptr makeReceiverParameter(
            const Token::Ptr& effect, const Token::Ptr& anchor);
    syntax::ExtensionDeclSyntax::Ptr parseExtensionDecl();
    // `protocol P { requirement* }` (spec 20.2). A requirement is parsed like a method whose body is
    // optional; the type checker rejects a body.
    syntax::ProtocolDeclSyntax::Ptr parseProtocolDecl();
    // `<T: P & Q, U>` after a function name (spec 20.4).
    std::vector<syntax::GenericParameterSyntax::Ptr> parseGenericParameters();
    syntax::ParameterDeclSyntax::Ptr parseParameter();
    syntax::StructDeclSyntax::Ptr parseStructDecl();
    syntax::StructFieldDeclSyntax::Ptr parseStructField();
    syntax::EnumDeclSyntax::Ptr parseEnumDecl();
    syntax::EnumCaseDeclSyntax::Ptr parseEnumCaseDecl();
    syntax::AssociatedTypeSyntax::Ptr parseAssociatedType();

    syntax::TypePtr parseType();
    syntax::TypePtr parseTypePrimary();
    syntax::TypePtr parseParenthesizedType();

    syntax::BlockExprSyntax::Ptr parseBlock();
    syntax::NodePtr parseBlockItem();
    syntax::WhileStmtSyntax::Ptr parseWhileStmt();
    syntax::NodePtr parseForStmt();

    syntax::ExprPtr parseExpression();
    syntax::ExprPtr parsePrecedence(int minimumBindingPower);
    syntax::ExprPtr parseCastExpr();
    syntax::ExprPtr parsePrefixExpr();
    syntax::ExprPtr parsePostfixExpr();
    syntax::ExprPtr parsePrimaryExpr();
    syntax::ExprPtr parseStringInterpolation();
    syntax::ExprPtr parseParenthesizedExpr();
    syntax::ExprPtr parseArrayOrDictionaryExpr();
    syntax::IfExprSyntax::Ptr parseIfExpr();
    syntax::ReturnExprSyntax::Ptr parseReturnExpr();
    syntax::MatchExprSyntax::Ptr parseMatchExpr();
    syntax::CallArgumentSyntax::Ptr parseCallArgument();
    [[nodiscard]] bool atIntrinsicTypeArguments(const syntax::ExprPtr& callee) const;
    std::vector<syntax::TypePtr> parseIntrinsicTypeArguments();
    std::vector<syntax::CallArgumentSyntax::Ptr> parseArgumentClause();

    syntax::PatternPtr parsePattern();
    syntax::EnumCasePatternSyntax::Ptr parseEnumCasePattern();
    syntax::PatternArgumentSyntax::Ptr parsePatternArgument();
    syntax::MatchArmSyntax::Ptr parseMatchArm();

    [[nodiscard]] bool isLiteral(TokenKind kind) const;
    [[nodiscard]] bool isExpressionStart(const Token::Ptr& token) const;
    [[nodiscard]] bool isTopLevelStart(const Token::Ptr& token) const;
    // At `[visibility] [mutating|consuming|borrowing] func`, i.e. a member method.
    [[nodiscard]] bool isMethodStart() const;
    // At `[visibility] [mutating|consuming|borrowing] deinit`.
    [[nodiscard]] bool isDeinitStart() const;
    // A method start that belongs to a body whose declaration began at
    // `declarationColumn`. A line-leading `func` at or left of that column
    // is the next top-level item of a body missing its `}`, not a member.
    [[nodiscard]] bool isNestedMethodStart(uint32_t declarationColumn) const;
    [[nodiscard]] bool isNestedAnnotation(uint32_t declarationColumn) const;
    // Column of the first token of the declaration whose keyword is at `keyword`,
    // including a preceding same-line visibility modifier.
    [[nodiscard]] uint32_t declarationColumn(size_t keyword) const;
    [[nodiscard]] bool isBlockItemStart(const Token::Ptr& token) const;
    [[nodiscard]] bool isAssignmentTarget(const syntax::ExprPtr& expression) const;
    [[nodiscard]] bool shouldParseReturnValue() const;
    [[nodiscard]] InfixInfo infixInfo(TokenKind kind) const;
    [[nodiscard]] bool isInfix(TokenKind kind) const;

    Token::Ptr expect(TokenKind kind, const std::string& spelling);
    Token::Ptr synthetic(TokenKind kind) const;
    void report(DiagnosticId id, SourceSpan span, std::string message);
    void addExpectedTokenFixIt(TokenKind kind);
    [[nodiscard]] bool tryAddExpectedTokenReplacementFixIt(TokenKind kind);
    void addTokenDeletionFixIt(SourceSpan span, std::string help);
    void reportMissingComma(std::string message);
    void reportExpected(DiagnosticId id, const std::string& expected);

    void enforceItemBoundary(bool topLevel);
    void synchronizeTopLevel();
    void synchronizeBlock();
    void synchronizeList(TokenKind closingKind);
    void synchronizeMatchArm();

    [[nodiscard]] SourceSpan spanFrom(size_t start) const;
    [[nodiscard]] SourceSpan insertionSpan() const;
    [[nodiscard]] SourceSpan tokenSpan(const Token::Ptr& token) const;

private:
    TokenCursor cursor;
    bool intrinsicTypeArguments;
    bool preludeAnnotations;
    std::vector<Diagnostic> diagnostics;
    std::vector<TokenKind> activeClosers;
    // Declarations a for-in loop adds before its loop; the enclosing block takes them.
    std::vector<syntax::NodePtr> pendingItems;
    size_t forLoopCount = 0;
    size_t nesting = 0;
    bool nestingExceeded = false;
    bool allowTrailingBlock = true;
};

[[nodiscard]] const char* diagnosticName(DiagnosticId id);
[[nodiscard]] std::string dump(const std::vector<Diagnostic>& diagnostics);

} // namespace joyeer::parser

#endif
