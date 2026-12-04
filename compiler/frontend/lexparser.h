#ifndef __joyeer_compiler_lexer_lexparser_h__
#define __joyeer_compiler_lexer_lexparser_h__

#include "sourcefile.h"
#include "compiler/diagnostics/diagnostic.h"

class LexParser {
public:
    explicit LexParser(Diagnostics* diagnostics);

    // Tokenize the source file. Existing output and cursor state are reset.
    void parse(const SourceFile::Ptr& sourceFile);
    
private:
    [[nodiscard]] bool atEnd() const;
    [[nodiscard]] char peek(size_t lookahead = 0) const;
    char advance();
    bool consumeIf(char expected);

    void skipTrivia();
    void consumeNewline();
    void parseLineComment();
    void parseBlockComment(size_t start, size_t startLine, size_t startColumn);

    void parseIdentifier();
    void parseNumberLiteral();
    void parseRadixLiteral(size_t start);
    void emitIntegerLiteral(size_t start, const std::string& digits, int radix);
    void parseStringLiteral();
    void parseStringSegment(bool continuation, size_t start, size_t openLine, size_t openColumn);
    void parseByteLiteral();
    void parseOperatorOrPunctuation();

    void emit(TokenKind kind, size_t start, std::string rawValue = {});
    void emitInvalid(size_t start, std::string rawValue = {});
    void report(size_t line, size_t column, const char* error, ...);

    [[nodiscard]] bool isIdentifierHead(char value) const;
    [[nodiscard]] bool isIdentifierTail(char value) const;
    [[nodiscard]] bool isMvpKeyword(TokenKind kind) const;
    [[nodiscard]] bool isMvpOperator(TokenKind kind) const;

private:
    size_t position = 0;
    size_t lineNumber = 0;
    size_t lineStartOffset = 0;
    size_t tokenLine = 0;
    size_t tokenColumn = 0;
    bool nextTokenStartsLine = true;

    struct InterpolationFrame {
        size_t openLine = 0;
        size_t openColumn = 0;
        int parenDepth = 0;
    };
    std::vector<InterpolationFrame> interpolationStack;

    // Source files
    SourceFile::Ptr sourcefile;

    Diagnostics* diagnostics;
};


#endif
