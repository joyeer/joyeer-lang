#include "compiler/frontend/lexparser.h"
#include "compiler/frontend/nameresolution.h"
#include "compiler/frontend/parser.h"
#include "compiler/frontend/sourcefile.h"
#include "compiler/diagnostics/diagnostic.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

using joyeer::semantic::DeferredResolutionKind;
using joyeer::semantic::NameResolutionDiagnosticId;
using joyeer::semantic::SymbolKind;
using joyeer::syntax::Kind;

std::string readFixture(const std::string& relativePath) {
    const std::string path = std::string(JOYEER_TESTS_DIR) + "/" + relativePath;
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("cannot open name-resolution fixture: " + path);
    }
    std::ostringstream content;
    content << input.rdbuf();
    return content.str();
}

class NameResolutionTest : public testing::Test {
protected:
    void resolve(const std::string& text) {
        lexerDiagnostics.errors.clear();
        source = std::make_shared<SourceFile>(text);
        LexParser lexer(&lexerDiagnostics);
        lexer.parse(source);
        ASSERT_TRUE(lexerDiagnostics.errors.empty());

        joyeer::parser::Parser parser(source->tokens);
        parseResult = parser.parse();
        if (!parseResult.diagnostics.empty()) {
            ADD_FAILURE() << joyeer::parser::dump(parseResult.diagnostics);
        }
        ASSERT_TRUE(parseResult.succeeded());

        resolution = joyeer::semantic::NameResolver().resolve(parseResult.root);
        ASSERT_NE(resolution.model, nullptr);
    }

    bool hasDiagnostic(NameResolutionDiagnosticId id) const {
        return std::any_of(
                resolution.diagnostics.begin(),
                resolution.diagnostics.end(),
                [id](const auto& diagnostic) { return diagnostic.id == id; });
    }

    const joyeer::semantic::Symbol& referenced(const joyeer::syntax::NodePtr& node) const {
        const auto id = resolution.model->referencedSymbol(node);
        EXPECT_TRUE(id.has_value());
        const auto* value = id.has_value() ? resolution.model->symbol(*id) : nullptr;
        EXPECT_NE(value, nullptr);
        return *value;
    }

    const joyeer::semantic::Symbol& declared(const joyeer::syntax::NodePtr& node) const {
        const auto id = resolution.model->declaredSymbol(node);
        EXPECT_TRUE(id.has_value());
        const auto* value = id.has_value() ? resolution.model->symbol(*id) : nullptr;
        EXPECT_NE(value, nullptr);
        return *value;
    }

    Diagnostics lexerDiagnostics;
    SourceFile::Ptr source;
    joyeer::parser::ParseResult parseResult;
    joyeer::semantic::NameResolutionResult resolution;
};

TEST_F(NameResolutionTest, ResolvesForwardFunctionsTypesParametersAndFields) {
    resolve(R"JOYEER(func first(item: Item): Int {
return second(item: item)
}
struct Item {
var count: Int
}
func second(item: Item): Int {
return item.count
}
)JOYEER");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    ASSERT_EQ(parseResult.root->items.size(), 3u);

    const auto first = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[0]);
    const auto itemType = std::static_pointer_cast<joyeer::syntax::NominalTypeSyntax>(
            first->parameters[0]->type);
    EXPECT_EQ(referenced(itemType).kind, SymbolKind::structure);
    EXPECT_EQ(referenced(itemType).name, "Item");

    const auto returnExpression = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            first->body->items[0]);
    const auto call = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(
            returnExpression->value);
    EXPECT_EQ(referenced(call->callee).kind, SymbolKind::function);
    EXPECT_EQ(referenced(call->callee).name, "second");

    const auto second = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[2]);
    const auto secondReturn = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            second->body->items[0]);
    const auto field = std::static_pointer_cast<joyeer::syntax::MemberExprSyntax>(
            secondReturn->value);
    EXPECT_EQ(referenced(field).kind, SymbolKind::structureField);
    EXPECT_EQ(referenced(field).name, "count");
}

TEST_F(NameResolutionTest, ResolvesGenericParameterAndProtocolSelfInTheirOwnScopes) {
    resolve(readFixture("name-resolution/generics.joyeer"));
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto protocol = std::static_pointer_cast<joyeer::syntax::ProtocolDeclSyntax>(
            parseResult.root->items[0]);
    const auto& requirement = protocol->requirements[0];
    EXPECT_EQ(referenced(requirement->parameters[0]->type).id, declared(protocol).id);
    EXPECT_EQ(referenced(requirement->returnType).id, declared(protocol).id);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[1]);
    const auto& parameter = function->genericParameters[0];
    EXPECT_EQ(declared(parameter).kind, SymbolKind::typeParameter);
    EXPECT_EQ(referenced(parameter->constraints[0]).id, declared(protocol).id);
    EXPECT_EQ(referenced(function->parameters[0]->type).id, declared(parameter).id);
    EXPECT_EQ(referenced(function->returnType).id, declared(parameter).id);
}

TEST_F(NameResolutionTest, GenericStructsEnumsAndExtensionsBindTheirTypeParameters) {
    resolve(readFixture("name-resolution/generic_types.joyeer"));
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto protocol = std::static_pointer_cast<joyeer::syntax::ProtocolDeclSyntax>(
            parseResult.root->items[0]);
    const auto box = std::static_pointer_cast<joyeer::syntax::StructDeclSyntax>(parseResult.root->items[1]);
    const auto& parameter = box->genericParameters[0];
    EXPECT_EQ(declared(parameter).kind, SymbolKind::typeParameter);
    EXPECT_EQ(referenced(parameter->constraints[0]).id, declared(protocol).id);
    EXPECT_EQ(referenced(box->fields[0]->type).id, declared(parameter).id);
    // Methods name the declaration's own parameter symbol, and its constraint's requirements.
    EXPECT_EQ(referenced(box->methods[1]->returnType).id, declared(parameter).id);
    const auto tree = std::static_pointer_cast<joyeer::syntax::EnumDeclSyntax>(parseResult.root->items[2]);
    EXPECT_EQ(referenced(tree->cases[1]->associatedTypes[0]->type).id, declared(tree->genericParameters[0]).id);
    // An extension header declares fresh parameters local to the extension.
    const auto extension = std::static_pointer_cast<joyeer::syntax::ExtensionDeclSyntax>(
            parseResult.root->items[3]);
    const auto& declaredParameters = resolution.model->extensionTypeParameters(extension);
    ASSERT_EQ(declaredParameters.size(), 1u);
    EXPECT_NE(declaredParameters[0], declared(parameter).id);
    EXPECT_EQ(referenced(extension->methods[1]->returnType).id, declaredParameters[0]);
    EXPECT_EQ(referenced(extension->extendedType).id, declared(box).id);
}

TEST_F(NameResolutionTest, GenericTypeParametersDoNotEscapeTheirDeclaration) {
    resolve("struct Box<T> { var value: T }\nfunc leak(value: T) {}\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::undefinedType));
    resolve("struct A<T> { var value: T }\nstruct B { var value: T }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::undefinedType));
}

TEST_F(NameResolutionTest, GenericParametersDoNotEscapeOrShareIdentity) {
    resolve("func first<T>(value: T) {}\nfunc second<T>(value: T) {}\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto first = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[0]);
    const auto second = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[1]);
    EXPECT_NE(declared(first->genericParameters[0]).id, declared(second->genericParameters[0]).id);
    resolve(readFixture("name-resolution/err/generic_scope.joyeer"));
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::undefinedType));
}

TEST_F(NameResolutionTest, PublicGenericSignaturesExposeConstraintsNotTheirOwnParameters) {
    resolve("public protocol P {}\n"
            "public func identity<T: P>(value: consuming T): T { return value }\n");
    EXPECT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    resolve("private protocol P {}\n"
            "public func identity<T: P>(value: consuming T): T { return value }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::inaccessibleExposedType));
}

TEST_F(NameResolutionTest, UnitTypeUsesBuiltinIdentityWhenVoidIsShadowed) {
    resolve("struct Void {}\nfunc accept(value: ()): () { return value }\n"
            "func run() { accept(value: ()) }\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[1]);
    EXPECT_EQ(referenced(function->parameters[0]->type).kind, SymbolKind::builtinType);
    EXPECT_EQ(referenced(function->returnType).kind, SymbolKind::builtinType);
}

TEST_F(NameResolutionTest, IndexesLoopControlLeavesInTheirContainingBlockScopes) {
    resolve("func run(flag: Bool) {\nbreak\ncontinue\nwhile flag {\n"
            "if flag { break }\ncontinue\n}\n}\n");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[0]);
    const auto loop = std::static_pointer_cast<joyeer::syntax::WhileStmtSyntax>(
            function->body->items[2]);
    const auto conditional = std::static_pointer_cast<joyeer::syntax::IfExprSyntax>(
            loop->body->items[0]);
    const auto checkLeaf = [&](const joyeer::syntax::NodePtr& statement,
                               const joyeer::syntax::BlockExprSyntax::Ptr& block,
                               Kind kind) {
        EXPECT_EQ(statement->kind, kind);
        const auto id = resolution.model->nodeId(statement);
        ASSERT_TRUE(id.has_value());
        EXPECT_EQ(resolution.model->node(*id), statement);
        const auto scope = resolution.model->introducedScope(block);
        ASSERT_TRUE(scope.has_value());
        EXPECT_EQ(resolution.model->containingScope(statement), scope);
        EXPECT_FALSE(resolution.model->introducedScope(statement).has_value());
        EXPECT_FALSE(resolution.model->declaredSymbol(statement).has_value());
        EXPECT_FALSE(resolution.model->referencedSymbol(statement).has_value());
        EXPECT_EQ(resolution.model->deferredReference(statement), nullptr);
    };
    checkLeaf(function->body->items[0], function->body, Kind::breakStmt);
    checkLeaf(function->body->items[1], function->body, Kind::continueStmt);
    checkLeaf(conditional->thenBranch->items[0], conditional->thenBranch, Kind::breakStmt);
    checkLeaf(loop->body->items[1], loop->body, Kind::continueStmt);
    EXPECT_EQ(referenced(loop->condition).name, "flag");
    EXPECT_EQ(referenced(conditional->condition).name, "flag");

    const auto second = joyeer::semantic::NameResolver().resolve(parseResult.root);
    ASSERT_TRUE(second.succeeded());
    EXPECT_EQ(joyeer::semantic::dump(*resolution.model),
              joyeer::semantic::dump(*second.model));
    EXPECT_EQ(resolution.model->nodeId(loop->body->items[1]),
              second.model->nodeId(loop->body->items[1]));
}

TEST_F(NameResolutionTest, ResolvesOperandsOfNotOrDivisionAndRemainder) {
    resolve("func run(flag: Bool, value: Int): Bool {\n"
            "return !flag || value / 2 % 3 == 0\n}\n");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[0]);
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[0]);
    const auto disjunction = std::static_pointer_cast<joyeer::syntax::BinaryExprSyntax>(
            returned->value);
    const auto negation = std::static_pointer_cast<joyeer::syntax::PrefixExprSyntax>(
            disjunction->left);
    EXPECT_EQ(referenced(negation->operand).name, "flag");
    const auto equality = std::static_pointer_cast<joyeer::syntax::BinaryExprSyntax>(
            disjunction->right);
    const auto remainder = std::static_pointer_cast<joyeer::syntax::BinaryExprSyntax>(
            equality->left);
    const auto quotient = std::static_pointer_cast<joyeer::syntax::BinaryExprSyntax>(
            remainder->left);
    EXPECT_EQ(referenced(quotient->left).name, "value");
    EXPECT_EQ(referenced(quotient->left).kind, SymbolKind::parameter);
}

TEST_F(NameResolutionTest, ResolvesStringUtf8FromTheBuiltinMemberScope) {
    resolve(R"JOYEER(func bytes(text: String): [UInt8] {
return text.utf8()
}
)JOYEER");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[0]);
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[0]);
    const auto call = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(
            returned->value);
    const auto member = std::static_pointer_cast<joyeer::syntax::MemberExprSyntax>(
            call->callee);

    EXPECT_EQ(referenced(member).kind, SymbolKind::builtinMember);
    EXPECT_EQ(referenced(member).name, "utf8");
    const auto target = resolution.model->callTarget(call);
    ASSERT_TRUE(target.has_value());
    EXPECT_EQ(resolution.model->symbol(*target)->name, "utf8");
}

// Since the dictionary switch (decision 0027) `get` is the library's `dict_get` method, not a builtin member.
TEST_F(NameResolutionTest, ResolvesDictionaryGetAsTheLibraryRoleMethod) {
    resolve("func lookup(values: [String: Int]): Int? {\n"
            "return values.get(key: \"answer\")\n}\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[0]);
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[0]);
    const auto call = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(returned->value);
    const auto& member = referenced(call->callee);
    EXPECT_EQ(member.kind, SymbolKind::method);
    EXPECT_EQ(member.libraryRole, joyeer::semantic::LibraryRole::dictGet);
    EXPECT_EQ(member.name, "get");
    EXPECT_FALSE(member.isMutable);
    ASSERT_TRUE(member.callable.has_value());
    ASSERT_TRUE(member.callable->receiver.has_value());
    EXPECT_EQ(member.callable->receiver->access, joyeer::syntax::AccessEffect::borrowing);
    ASSERT_EQ(member.callable->parameters.size(), 1u);
    EXPECT_EQ(member.callable->parameters[0].label, std::optional<std::string>("key"));
    EXPECT_EQ(member.callable->parameters[0].access, joyeer::syntax::AccessEffect::borrowing);
}

TEST_F(NameResolutionTest, RejectsDictionaryGetArgumentLabelsAndArity) {
    for (const auto* call : { "values.get()", "values.get(\"answer\")",
                             "values.get(value: \"answer\")",
                             "values.get(key: \"answer\", key: \"extra\")" }) {
        SCOPED_TRACE(call);
        resolve(std::string("func lookup(values: [String: Int]) {\n") + call + "\n}\n");
        EXPECT_FALSE(resolution.succeeded());
    }
}

        TEST_F(NameResolutionTest, ResolvesArrayAppendFromTheRoleDeclarationsMemberScope) {
            resolve(R"JOYEER(func add(values: inout [Int]) {
        &values.append(element: 42)
        }
        )JOYEER");

            ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
            const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
                    parseResult.root->items[0]);
            const auto access = std::static_pointer_cast<joyeer::syntax::AccessExprSyntax>(
                    function->body->items[0]);
            const auto call = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(
                    access->operand);
            const auto member = std::static_pointer_cast<joyeer::syntax::MemberExprSyntax>(
                    call->callee);

            EXPECT_EQ(referenced(member).kind, SymbolKind::method);
            EXPECT_EQ(referenced(member).name, "append");
            const auto target = resolution.model->callTarget(call);
            ASSERT_TRUE(target.has_value());
            EXPECT_EQ(resolution.model->symbol(*target)->name, "append");
        }

        TEST_F(NameResolutionTest, ResolvesExplicitByteConversionsFromThePrelude) {
            resolve(R"JOYEER(func convert(value: UInt8): String {
        print(value: byteToInt(value: value))
        return byteToString(value: value)
        }
        )JOYEER");

            ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
            const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
                    parseResult.root->items[0]);
            const auto printCall = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(
                    function->body->items[0]);
            const auto integerCall = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(
                    printCall->arguments[0]->value);
            const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
                    function->body->items[1]);
            const auto stringCall = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(
                    returned->value);
            EXPECT_EQ(referenced(integerCall->callee).name, "byteToInt");
            EXPECT_EQ(referenced(stringCall->callee).name, "byteToString");
        }

TEST_F(NameResolutionTest, ResolvesMemberChainsThroughLaterTypeSignatures) {
    resolve(R"JOYEER(func read(node: Node): Int {
return node.child.value
}
struct Node {
var child: Child
}
struct Child {
var value: Int
}
)JOYEER");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[0]);
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[0]);
    const auto valueMember = std::static_pointer_cast<joyeer::syntax::MemberExprSyntax>(
            returned->value);
    const auto childMember = std::static_pointer_cast<joyeer::syntax::MemberExprSyntax>(
            valueMember->base);

    EXPECT_EQ(referenced(childMember).name, "child");
    EXPECT_EQ(referenced(valueMember).name, "value");
    EXPECT_EQ(resolution.model->deferredReference(valueMember), nullptr);
}

TEST_F(NameResolutionTest, UsesDistinctSymbolsForNestedShadowing) {
    resolve(R"JOYEER(func choose(value: Int): Int {
let copy = value
if true {
let copy = 2
return copy
}
return copy
}
)JOYEER");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[0]);
    const auto outerBinding = std::static_pointer_cast<joyeer::syntax::BindingDeclSyntax>(
            function->body->items[0]);
    const auto conditional = std::static_pointer_cast<joyeer::syntax::IfExprSyntax>(
            function->body->items[1]);
    const auto innerBinding = std::static_pointer_cast<joyeer::syntax::BindingDeclSyntax>(
            conditional->thenBranch->items[0]);
    const auto innerReturn = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            conditional->thenBranch->items[1]);
    const auto outerReturn = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[2]);

    const auto outerSymbol = resolution.model->declaredSymbol(outerBinding);
    const auto innerSymbol = resolution.model->declaredSymbol(innerBinding);
    ASSERT_TRUE(outerSymbol.has_value());
    ASSERT_TRUE(innerSymbol.has_value());
    EXPECT_NE(*outerSymbol, *innerSymbol);
    EXPECT_EQ(resolution.model->referencedSymbol(innerReturn->value), innerSymbol);
    EXPECT_EQ(resolution.model->referencedSymbol(outerReturn->value), outerSymbol);
}

TEST_F(NameResolutionTest, DiagnosesDuplicateUndefinedNameAndUndefinedType) {
    resolve(R"JOYEER(func broken(value: Missing): Int {
let duplicate = 1
let duplicate = 2
return absent
}
)JOYEER");

    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::duplicateDeclaration));
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::undefinedName));
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::undefinedType));
}

TEST_F(NameResolutionTest, ResolvesMembersEnumCasesAndSynthesizedInitializers) {
    resolve(R"JOYEER(enum Value { Empty, Number(Int), }
struct Box {
var value: Value
var count: Int = 0
}
func make(box: Box): Value {
let copied = box.value
let created = Box(value: copied)
return Value.Number(1)
}
)JOYEER");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[2]);
    const auto copied = std::static_pointer_cast<joyeer::syntax::BindingDeclSyntax>(
            function->body->items[0]);
    const auto field = std::static_pointer_cast<joyeer::syntax::MemberExprSyntax>(
            copied->initializer);
    EXPECT_EQ(referenced(field).kind, SymbolKind::structureField);
    EXPECT_EQ(referenced(field).name, "value");

    const auto created = std::static_pointer_cast<joyeer::syntax::BindingDeclSyntax>(
            function->body->items[1]);
    const auto initializerCall = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(
            created->initializer);
    const auto initializerTarget = resolution.model->callTarget(initializerCall);
    ASSERT_TRUE(initializerTarget.has_value());
    EXPECT_EQ(resolution.model->symbol(*initializerTarget)->kind,
              SymbolKind::synthesizedInitializer);

    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[2]);
    const auto caseCall = std::static_pointer_cast<joyeer::syntax::CallExprSyntax>(
            returned->value);
    const auto caseTarget = resolution.model->callTarget(caseCall);
    ASSERT_TRUE(caseTarget.has_value());
    EXPECT_EQ(resolution.model->symbol(*caseTarget)->kind, SymbolKind::enumCase);
    EXPECT_EQ(resolution.model->symbol(*caseTarget)->name, "Number");
}

TEST_F(NameResolutionTest, ValidatesOrdinaryCallLabelsAndOrder) {
    resolve(R"JOYEER(func target(first: Int, second: Int): Int {
return first
}
func caller(): Int {
return target(second: 2, first: 1)
}
)JOYEER");

    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::argumentOutOfOrder));
}

TEST_F(NameResolutionTest, BindsQualifiedEnumPatternsInsideEachMatchArm) {
    resolve(R"JOYEER(enum Value { Empty, Number(Int), }
func read(value: Value): Int {
return match value {
Value.Number(number) => number,
Value.Empty => 0,
}
}
)JOYEER");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[1]);
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[0]);
    const auto match = std::static_pointer_cast<joyeer::syntax::MatchExprSyntax>(
            returned->value);
    const auto casePattern = std::static_pointer_cast<joyeer::syntax::EnumCasePatternSyntax>(
            match->arms[0]->pattern);
    EXPECT_EQ(referenced(casePattern).kind, SymbolKind::enumCase);
    EXPECT_EQ(referenced(casePattern).name, "Number");

    const auto payloadBinding = std::static_pointer_cast<joyeer::syntax::BindingPatternSyntax>(
            casePattern->arguments[0]->pattern);
    const auto payloadSymbol = resolution.model->declaredSymbol(payloadBinding);
    ASSERT_TRUE(payloadSymbol.has_value());
    EXPECT_EQ(resolution.model->referencedSymbol(match->arms[0]->body), payloadSymbol);
    EXPECT_NE(resolution.model->introducedScope(match->arms[0]),
              resolution.model->introducedScope(match->arms[1]));
}

TEST_F(NameResolutionTest, RecordsContextualCasesForTypeDirectedResolution) {
    resolve(R"JOYEER(enum Value { Number(Int), }
func wrap(value: Int): Value {
return .Number(value)
}
)JOYEER");

    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[1]);
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[0]);
    const auto deferred = resolution.model->deferredReference(returned->value);
    ASSERT_NE(deferred, nullptr);
    EXPECT_EQ(deferred->kind, DeferredResolutionKind::contextualEnumCaseNeedsType);
    EXPECT_EQ(deferred->name, "Number");
}

TEST_F(NameResolutionTest, DefersMemberLookupWhenLocalTypeNeedsInference) {
        resolve(R"JOYEER(struct Box { var value: Int }
func read(box: Box): Int {
let inferred = box
return inferred.value
}
)JOYEER");

        ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
        const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
                        parseResult.root->items[1]);
        const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
                        function->body->items[1]);
        const auto deferred = resolution.model->deferredReference(returned->value);
        ASSERT_NE(deferred, nullptr);
        EXPECT_EQ(deferred->kind, DeferredResolutionKind::memberNeedsBaseType);
        EXPECT_EQ(deferred->name, "value");
}

TEST_F(NameResolutionTest, SemanticIdsAndDumpAreDeterministic) {
        resolve(R"JOYEER(struct Value { var number: Int }
func read(value: Value): Int {
return value.number
}
)JOYEER");

        ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
        const auto second = joyeer::semantic::NameResolver().resolve(parseResult.root);
        ASSERT_TRUE(second.succeeded());
        EXPECT_EQ(joyeer::semantic::dump(*resolution.model),
                          joyeer::semantic::dump(*second.model));
}

        TEST_F(NameResolutionTest, SkipsParserRecoveryNodesWithoutCascading) {
            const auto functionName = std::make_shared<Token>(
                    identifier,
                    "recovered",
                    SourceSpan { 5, 9 },
                    0,
                    5,
                    false);
            const auto error = std::make_shared<joyeer::syntax::ErrorExprSyntax>(
                    SourceSpan { 20, 1 });
            const auto body = std::make_shared<joyeer::syntax::BlockExprSyntax>(
                    SourceSpan { 18, 4 },
                    std::vector<joyeer::syntax::NodePtr> { error });
            const auto function = std::make_shared<joyeer::syntax::FunctionDeclSyntax>(
                    SourceSpan { 0, 22 },
                    functionName,
                    std::vector<joyeer::syntax::ParameterDeclSyntax::Ptr> {},
                    nullptr,
                    body);
            const auto root = std::make_shared<joyeer::syntax::SourceFileSyntax>(
                    SourceSpan { 0, 22 },
                    std::vector<joyeer::syntax::NodePtr> {
                        std::make_shared<joyeer::syntax::ErrorDeclSyntax>(SourceSpan { 0, 1 }),
                        function,
                    });

            const auto recovered = joyeer::semantic::NameResolver().resolve(root);
            EXPECT_TRUE(recovered.succeeded()) << joyeer::semantic::dump(recovered.diagnostics);
            ASSERT_NE(recovered.model, nullptr);
            EXPECT_TRUE(recovered.model->declaredSymbol(function).has_value());
            EXPECT_TRUE(recovered.model->containingScope(error).has_value());
        }

TEST_F(NameResolutionTest, DiagnosesUnknownMemberWhenBaseTypeIsKnown) {
    resolve(R"JOYEER(struct Box { var value: Int }
func read(box: Box): Int {
return box.missing
}
)JOYEER");

    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::unknownMember));
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[1]);
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[0]);
    EXPECT_EQ(resolution.model->deferredReference(returned->value), nullptr);
}

const joyeer::semantic::Symbol* findSymbol(
        const joyeer::semantic::SemanticModel& model, SymbolKind kind, const std::string& name) {
    for (const auto& symbol : model.symbols()) {
        if (symbol.kind == kind && symbol.name == name) return &symbol;
    }
    return nullptr;
}

TEST_F(NameResolutionTest, MethodsAreMembersWithAReceiverOutsideTheCallParameters) {
    resolve("struct Counter {\n"
            "    var count: Int\n"
            "    func read(): Int { return self.count }\n"
            "    mutating func add(by amount: Int, twice: Bool) { &self.count += amount }\n"
            "    consuming func done(): Int { return self.count }\n"
            "}\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto& model = *resolution.model;

    const auto* counter = findSymbol(model, SymbolKind::structure, "Counter");
    ASSERT_NE(counter, nullptr);
    ASSERT_TRUE(counter->memberScope.has_value());
    const auto& members = model.scope(*counter->memberScope)->values;
    ASSERT_TRUE(members.contains("read"));
    ASSERT_TRUE(members.contains("add"));
    ASSERT_TRUE(members.contains("done"));

    const auto& read = *model.symbol(members.at("read"));
    EXPECT_EQ(read.kind, SymbolKind::method);
    EXPECT_EQ(read.containingSymbol, counter->id);
    ASSERT_TRUE(read.callable.has_value());
    ASSERT_TRUE(read.callable->receiver.has_value());
    EXPECT_TRUE(read.callable->parameters.empty());
    EXPECT_EQ(read.callable->receiver->access, joyeer::syntax::AccessEffect::borrowing);
    EXPECT_EQ(read.callable->receiver->type, counter->id);

    const auto& add = *model.symbol(members.at("add"));
    EXPECT_EQ(add.callable->receiver->access, joyeer::syntax::AccessEffect::inout);
    ASSERT_EQ(add.callable->parameters.size(), 2u);
    EXPECT_EQ(add.callable->parameters[0].label, std::optional<std::string>("by"));
    EXPECT_EQ(add.callable->parameters[1].label, std::optional<std::string>("twice"));
    EXPECT_EQ(model.symbol(members.at("done"))->callable->receiver->access,
              joyeer::syntax::AccessEffect::consuming);
}

TEST_F(NameResolutionTest, ExtensionAddsMethodsToATypeDeclaredLater) {
    resolve("extension Counter {\n"
            "    func isZero(): Bool { return self.count == 0 }\n"
            "}\n"
            "struct Counter { var count: Int }\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto* counter = findSymbol(*resolution.model, SymbolKind::structure, "Counter");
    ASSERT_NE(counter, nullptr);
    const auto& members = resolution.model->scope(*counter->memberScope)->values;
    ASSERT_TRUE(members.contains("isZero"));
    EXPECT_EQ(resolution.model->symbol(members.at("isZero"))->kind, SymbolKind::method);
}

TEST_F(NameResolutionTest, SelfDenotesTheEnclosingTypeInSignaturesBodiesAndEnums) {
    resolve("struct Square {\n"
            "    let side: Int\n"
            "    func scaled(by factor: Int): Self { return Self(side: self.side * factor) }\n"
            "}\n"
            "enum Light {\n"
            "    Red,\n"
            "    Green\n"
            "    func other(): Self { return Self.Green }\n"
            "}\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto& model = *resolution.model;
    const auto* square = findSymbol(model, SymbolKind::structure, "Square");
    const auto* light = findSymbol(model, SymbolKind::enumeration, "Light");
    ASSERT_NE(square, nullptr);
    ASSERT_NE(light, nullptr);

    const auto* scaled = findSymbol(model, SymbolKind::method, "scaled");
    ASSERT_NE(scaled, nullptr);
    EXPECT_EQ(scaled->declaredType, square->id);
    const auto* other = findSymbol(model, SymbolKind::method, "other");
    ASSERT_NE(other, nullptr);
    EXPECT_EQ(other->declaredType, light->id);

    // `Self(...)` calls the synthesized initializer of the enclosing struct.
    const auto scaledDeclaration = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            model.node(*scaled->declaration));
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            scaledDeclaration->body->items[0]);
    const auto target = model.callTarget(returned->value);
    ASSERT_TRUE(target.has_value());
    EXPECT_EQ(model.symbol(*target)->kind, SymbolKind::synthesizedInitializer);
}

TEST_F(NameResolutionTest, MethodCallResolvesThroughTheReceiversDeclaredType) {
    resolve("struct Counter {\n"
            "    var count: Int\n"
            "    func read(): Int { return self.count }\n"
            "}\n"
            "func run(counter: Counter): Int { return counter.read() }\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto function = std::static_pointer_cast<joyeer::syntax::FunctionDeclSyntax>(
            parseResult.root->items[1]);
    const auto returned = std::static_pointer_cast<joyeer::syntax::ReturnExprSyntax>(
            function->body->items[0]);
    const auto target = resolution.model->callTarget(returned->value);
    ASSERT_TRUE(target.has_value());
    EXPECT_EQ(resolution.model->symbol(*target)->kind, SymbolKind::method);
}

TEST_F(NameResolutionTest, RejectsSelfOutsideATypeAndTypesNamedSelf) {
    resolve("func free(value: Self) { }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::selfOutsideType));

    resolve("func free(): Int { return Self(side: 1) }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::selfOutsideType));

    resolve("struct Self { var n: Int }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::reservedName));
}

TEST_F(NameResolutionTest, RejectsInvalidExtensionTargetsAndDuplicateMembers) {
    resolve("extension Int { func twice(): Int { return 2 } }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::invalidExtensionTarget));

    resolve("extension Missing { func twice(): Int { return 2 } }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::undefinedType));

    resolve("struct C {\n"
            "    var n: Int\n"
            "    func a() { }\n"
            "    func a() { }\n"
            "}\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::duplicateDeclaration));

    resolve("struct C {\n"
            "    var n: Int\n"
            "    func n() { }\n"
            "}\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::duplicateDeclaration));
}

TEST_F(NameResolutionTest, MethodsCannotExposeLessAccessibleTypesThanTheirOwner) {
    resolve("struct Hidden { var n: Int }\n"
            "public struct Shown {\n"
            "    var n: Int\n"
            "    public func leak(): Hidden { return Hidden(n: 1) }\n"
            "}\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::inaccessibleExposedType));
}

TEST_F(NameResolutionTest, GenericTypesCannotExposeLessAccessibleConstraintProtocols) {
    resolve("protocol Hidden { }\n"
            "public struct Shown<T: Hidden> {\n"
            "    var value: T\n"
            "}\n"
            "public enum Choice<T: Hidden> {\n"
            "    Some(T),\n"
            "    None\n"
            "}\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::inaccessibleExposedType));
}

TEST_F(NameResolutionTest, ResolvesAllLexicalNamesInJsonMvpFixture) {
    resolve(readFixture("parser/ok/json_mvp.joyeer"));

    EXPECT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    EXPECT_FALSE(resolution.model->deferredReferences().empty());
    EXPECT_TRUE(std::all_of(
            resolution.model->deferredReferences().begin(),
            resolution.model->deferredReferences().end(),
            [&](const auto& deferred) {
                return resolution.model->isPreludeSource(deferred.span) ||
                       deferred.kind == DeferredResolutionKind::contextualEnumCaseNeedsType ||
                       deferred.kind == DeferredResolutionKind::contextualEnumPatternNeedsType;
            }));
}


// Decision 0015, stage 3: a struct's `deinit` is a member with an `inout` receiver and no
// call parameters. `deinit` is a keyword, so no source text can name or call it.
TEST_F(NameResolutionTest, ADeinitIsAMemberWithAnInoutReceiverAndNoParameters) {
    resolve("struct Handle {\n"
            "    var fd: Int\n"
            "    deinit() { &self.fd = -1 }\n"
            "}\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto& model = *resolution.model;

    const auto* handle = findSymbol(model, SymbolKind::structure, "Handle");
    ASSERT_NE(handle, nullptr);
    const auto& members = model.scope(*handle->memberScope)->values;
    ASSERT_TRUE(members.contains("deinit"));
    const auto& deinitializer = *model.symbol(members.at("deinit"));
    EXPECT_EQ(deinitializer.kind, SymbolKind::method);
    EXPECT_EQ(deinitializer.containingSymbol, handle->id);
    ASSERT_TRUE(deinitializer.callable.has_value());
    ASSERT_TRUE(deinitializer.callable->receiver.has_value());
    EXPECT_TRUE(deinitializer.callable->parameters.empty());
    EXPECT_EQ(deinitializer.callable->receiver->access, joyeer::syntax::AccessEffect::inout);
    EXPECT_EQ(deinitializer.callable->receiver->type, handle->id);
    EXPECT_EQ(deinitializer.declaredType, findSymbol(model, SymbolKind::builtinType, "Void")->id);

    // The syntax node is the way later stages find it.
    const auto declaration = std::static_pointer_cast<joyeer::syntax::StructDeclSyntax>(
            model.node(*handle->declaration));
    ASSERT_NE(declaration->deinitializer, nullptr);
    EXPECT_EQ(model.declaredSymbol(declaration->deinitializer), deinitializer.id);
}

TEST_F(NameResolutionTest, ADeinitBodyResolvesSelfFieldsAndSelfType) {
    resolve("struct Handle {\n"
            "    var fd: Int\n"
            "    deinit() {\n"
            "        let open: Int = self.fd\n"
            "        let copy: Self = self\n"
            "    }\n"
            "}\n");
    EXPECT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);

    resolve("struct Handle {\n"
            "    var fd: Int\n"
            "    deinit() { let open: Int = missing }\n"
            "}\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::undefinedName));
}

TEST_F(NameResolutionTest, ADeinitIntroducesAFunctionScopeWithTheReceiver) {
    resolve("struct Handle {\n"
            "    var fd: Int\n"
            "    deinit() { }\n"
            "}\n");
    ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);
    const auto* handle = findSymbol(*resolution.model, SymbolKind::structure, "Handle");
    ASSERT_NE(handle, nullptr);
    const auto declaration = std::static_pointer_cast<joyeer::syntax::StructDeclSyntax>(
            resolution.model->node(*handle->declaration));
    ASSERT_NE(declaration->deinitializer, nullptr);
    const auto scope = resolution.model->introducedScope(declaration->deinitializer);
    ASSERT_TRUE(scope.has_value());
    EXPECT_TRUE(resolution.model->scope(*scope)->values.contains("self"));
}


// The labels, their order and the argument count of `spawn` are name resolution's ordinary call rules.
TEST_F(NameResolutionTest, SpawnLabelsOrderAndCountAreCheckedLikeAnyCall) {
    resolve(std::string("func square(value: consuming Int): Int { return value }\n") +
            "func f() { let h = spawn(input: consume 1, function: square) }\n");
    EXPECT_FALSE(resolution.succeeded());
    resolve(std::string("func square(value: consuming Int): Int { return value }\n") +
            "func f() { let h = spawn(function: square) }\n");
    EXPECT_FALSE(resolution.succeeded());
}

TEST_F(NameResolutionTest, DefaultParameterExpressionsRejectParameterAndSelfReferences) {
    resolve("let width: Int = 100\n"
            "func box(width: Int, height: Int = width): Int { return width + height }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::parameterInDefaultExpression))
            << joyeer::semantic::dump(resolution.diagnostics);

    resolve("struct S {\n"
            "    var x: Int\n"
            "    func f(y: Int = self.x): Int { return y }\n"
            "}\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::parameterInDefaultExpression))
            << joyeer::semantic::dump(resolution.diagnostics);

    // Distinct external label is also blocked from accidental reference.
    resolve("let from: Int = 1\n"
            "func step(from start: Int, count: Int = from): Int { return start + count }\n");
    EXPECT_TRUE(hasDiagnostic(NameResolutionDiagnosticId::parameterInDefaultExpression))
            << joyeer::semantic::dump(resolution.diagnostics);
}

} // namespace
