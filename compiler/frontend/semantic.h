#ifndef __joyeer_compiler_semantic_h__
#define __joyeer_compiler_semantic_h__

#include "syntax.h"

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class SourceFile;

namespace joyeer::semantic {

using NodeId = uint32_t;
using SymbolId = uint32_t;
using ScopeId = uint32_t;

inline constexpr NodeId invalidNodeId = std::numeric_limits<NodeId>::max();
inline constexpr SymbolId invalidSymbolId = std::numeric_limits<SymbolId>::max();
inline constexpr ScopeId invalidScopeId = std::numeric_limits<ScopeId>::max();

enum class ScopeKind {
    prelude,
    module,
    file,
    function,
    block,
    typeMembers,
    matchArm,
};

enum class SymbolNamespace {
    value,
    type,
};

enum class SymbolKind {
    builtinType,
    builtinFunction,
    builtinMember,
    builtinEnumCase,
    binding,
    parameter,
    function,
    structure,
    structureField,
    synthesizedInitializer,
    enumeration,
    enumCase,
    patternBinding,
    method,
    // `protocol P` (spec 20.2); its member scope holds the requirements, which are methods.
    // The prelude `Copyable` is one with no requirements.
    protocol,
    // `T` in `func f<T: P>` (spec 20.4). Its member scope holds the requirements of its
    // constraint protocols, so `t.m()` resolves to a requirement.
    typeParameter,
};

enum class LibraryRole {
    none,
    taskStart,
    taskHandle,
    channelCreate,
    channelSender,
    channelReceiver,
    storedConsumer,
    // The enums `Optional` and `Result` that `T?`, `nil` and postfix `?` bind to (decision 0024).
    optional,
    result,
    // The library array (decision 0025): the struct, and the methods the compiler calls.
    arrayType,
    arrayElement,
    arrayCopy,
    containerEnd,
    // The method a literal calls on an inert zero value to build the array (decision 0026).
    arrayLiteral,
    // Optional collection-block helpers on Array<T> (decision 0042).
    arrayAppend,
    arraySpliceMove,
    arraySpliceCopy,
    // The library dictionary (decision 0027): the struct, the methods the compiler calls, the public `get`, and
    // the private entry struct whose layout a literal packs.
    dictType,
    dictElement,
    dictSet,
    dictGet,
    dictCopy,
    dictLiteral,
    dictEntry,
    // The String operations of the collections prelude (decision 0028 stage 3): private functions that lowering
    // calls for `s.count`, `s[i]`, `+`, `==` and `!=`, and the orderings; and the library array's method that
    // `s.utf8()` calls on an inert zero `[UInt8]`, which is instantiated only for that type.
    stringCount,
    stringByte,
    stringConcat,
    stringEqual,
    stringOrder,
    stringUtf8,
    stringFormatInt,
    stringFormatUint,
    stringFormatFloat,
    stringFormatDouble,
    stringFormatBool,
    // The prelude protocol `Equatable` that `==` and `!=` bind to, and the collections prelude's generic function that
    // is the witness of `[X]` (decision 0031, spec 20.13).
    equatable,
    arrayEqual,
};

enum class CallableKind {
    function,
    structureInitializer,
    enumCase,
};

enum class DeferredResolutionKind {
    memberNeedsBaseType,
    contextualEnumCaseNeedsType,
    contextualEnumPatternNeedsType,
    callNeedsCalleeType,
};

struct CallableParameter {
    std::optional<std::string> label;
    bool required = true;
    std::optional<NodeId> declaration;
    std::optional<NodeId> typeSyntax;
    std::optional<SymbolId> type;
    syntax::AccessEffect access = syntax::AccessEffect::borrowing;
    bool isCollect = false;
};

// The implicit `self` of a method. It is deliberately not part of
// `CallableSignature::parameters`: call arguments never name it, so label
// matching and argument access checks see only the written parameters.
struct CallableReceiver {
    std::optional<NodeId> declaration;
    // `inout` is a `mutating` receiver.
    syntax::AccessEffect access = syntax::AccessEffect::borrowing;
    std::optional<SymbolId> type;
};

struct CallableSignature {
    CallableKind kind;
    bool acceptsArgumentClause = true;
    std::vector<CallableParameter> parameters;
    std::optional<CallableReceiver> receiver;
};

struct Symbol {
    SymbolId id = invalidSymbolId;
    SymbolKind kind;
    SymbolNamespace nameSpace;
    std::string name;
    ScopeId ownerScope = invalidScopeId;
    SourceSpan span;
    std::optional<NodeId> declaration;
    std::optional<SymbolId> containingSymbol;
    std::optional<ScopeId> memberScope;
    std::optional<SymbolId> declaredType;
    std::optional<SymbolId> synthesizedInitializer;
    // The type parameters of a generic struct or enum in declaration order (spec 20.12); they live in
    // its member scope.
    std::vector<SymbolId> typeParameters;
    std::optional<CallableSignature> callable;
    bool isMutable = false;
    bool isInvalid = false;
    syntax::Visibility visibility = syntax::Visibility::public_;
    uint32_t moduleId = 0;
    bool isRootModule = true;
    LibraryRole libraryRole = LibraryRole::none;
    bool acceptsLinearArguments = false;
    bool mustTransferParameter = false;
    // The `count` field of an `array_type` struct: readable from any file, writable only where it is
    // declared (decision 0025).
    bool readableOutsideDeclaration = false;
};

struct Scope {
    ScopeId id = invalidScopeId;
    ScopeKind kind;
    std::optional<ScopeId> parent;
    std::optional<NodeId> owner;
    std::unordered_map<std::string, SymbolId> values;
    std::unordered_map<std::string, SymbolId> types;
};

struct DeferredReference {
    NodeId node = invalidNodeId;
    DeferredResolutionKind kind;
    std::string name;
    SourceSpan span;
};

class NameResolutionBuilder;

class SemanticModel {
public:
    using Ptr = std::shared_ptr<SemanticModel>;

    [[nodiscard]] const syntax::SourceFileSyntax::Ptr& root() const;
    [[nodiscard]] const syntax::SourceFileSyntax::Ptr& compilationRoot() const;
    // The bundled prelude sources in source-identity order (each is one past the previous).
    [[nodiscard]] const std::vector<std::shared_ptr<SourceFile>>& preludeSources() const;
    [[nodiscard]] std::optional<uint32_t> contractsPreludeSourceId() const { return contractsPreludeSourceId_; }
    [[nodiscard]] ScopeId preludeScope() const;
    // The prelude enum bound to `optional` or `result` (decision 0024); empty until the role prelude
    // is collected, and when the bundle lacks it.
    [[nodiscard]] std::optional<SymbolId> roleSymbol(LibraryRole role) const;
    [[nodiscard]] ScopeId fileScope() const;

    [[nodiscard]] std::optional<NodeId> nodeId(const syntax::NodePtr& node) const;
    [[nodiscard]] const syntax::NodePtr& node(NodeId id) const;
    [[nodiscard]] const Symbol* symbol(SymbolId id) const;
    [[nodiscard]] const Scope* scope(ScopeId id) const;

    [[nodiscard]] std::optional<ScopeId> containingScope(const syntax::NodePtr& node) const;
    [[nodiscard]] std::optional<ScopeId> introducedScope(const syntax::NodePtr& node) const;
    [[nodiscard]] std::optional<SymbolId> declaredSymbol(const syntax::NodePtr& node) const;
    [[nodiscard]] std::optional<SymbolId> referencedSymbol(const syntax::NodePtr& node) const;
    [[nodiscard]] std::optional<SymbolId> qualifierSymbol(const syntax::NodePtr& node) const;
    [[nodiscard]] std::optional<SymbolId> callTarget(const syntax::NodePtr& node) const;
    [[nodiscard]] const DeferredReference* deferredReference(const syntax::NodePtr& node) const;
    // The type parameters an `extension Box<T>` header declares, in order (spec 20.12.2); empty for
    // any other node. Each is a `typeParameter` symbol local to the extension.
    [[nodiscard]] const std::vector<SymbolId>& extensionTypeParameters(const syntax::NodePtr& node) const;

    [[nodiscard]] const std::vector<Symbol>& symbols() const;
    [[nodiscard]] const std::vector<Scope>& scopes() const;
    [[nodiscard]] const std::vector<DeferredReference>& deferredReferences() const;
    [[nodiscard]] bool isAccessible(SymbolId symbol, SourceSpan use) const;
    [[nodiscard]] bool isModuleQualified(const syntax::NodePtr& node) const;
    [[nodiscard]] bool isRuntimeSource(SourceSpan span) const;
    [[nodiscard]] bool isCoreSource(SourceSpan span) const;
    [[nodiscard]] bool isPreludeSource(SourceSpan span) const;
    // The module whose source contains `span` (the root module is 0).
    [[nodiscard]] uint32_t moduleOf(SourceSpan span) const;
    // The name a module was compiled under (the root module is index 0), or null for an unknown index.
    [[nodiscard]] const std::string* moduleName(uint32_t module) const;

private:
    friend class NameResolutionBuilder;
    friend class NameResolver;
    friend std::string dump(const SemanticModel& model);

    explicit SemanticModel(syntax::SourceFileSyntax::Ptr root);

    syntax::SourceFileSyntax::Ptr root_;
    syntax::SourceFileSyntax::Ptr compilationRoot_;
    std::vector<std::shared_ptr<SourceFile>> preludeSourceFiles_;
    std::optional<uint32_t> contractsPreludeSourceId_;
    ScopeId preludeScope_ = invalidScopeId;
    std::optional<SymbolId> optionalSymbol_;
    std::optional<SymbolId> resultSymbol_;
    std::optional<SymbolId> arraySymbol_;
    // The dictionary role and its entry struct, when the collections prelude declares them (decision 0027). Until
    // the switch `[K: V]` stays builtin, so a prelude without them is valid.
    std::optional<SymbolId> dictSymbol_;
    std::optional<SymbolId> dictEntrySymbol_;
    std::optional<SymbolId> equatableSymbol_;
    ScopeId fileScope_ = invalidScopeId;

    std::vector<syntax::NodePtr> nodes_;
    std::vector<Symbol> symbols_;
    std::vector<Scope> scopes_;
    std::vector<DeferredReference> deferredReferences_;

    std::unordered_map<const syntax::Node*, NodeId> nodeIds_;
    std::unordered_map<NodeId, ScopeId> containingScopes_;
    std::unordered_map<NodeId, ScopeId> introducedScopes_;
    std::unordered_map<NodeId, SymbolId> declarationSymbols_;
    std::unordered_map<NodeId, SymbolId> referenceSymbols_;
    std::unordered_map<NodeId, SymbolId> qualifierSymbols_;
    std::unordered_map<NodeId, SymbolId> callTargets_;
    std::unordered_map<NodeId, size_t> deferredReferenceIndices_;
    std::unordered_map<NodeId, std::vector<SymbolId>> extensionTypeParameters_;
    std::unordered_map<uint32_t, uint32_t> sourceModules_;
    std::unordered_map<uint32_t, bool> runtimeSources_;
    std::unordered_map<uint32_t, bool> coreSources_;
    std::unordered_map<uint32_t, bool> preludeSources_;
    std::vector<std::string> moduleNames_;
    std::unordered_map<NodeId, bool> moduleQualified_;
};

[[nodiscard]] const char* scopeKindName(ScopeKind kind);
[[nodiscard]] const char* symbolKindName(SymbolKind kind);
[[nodiscard]] const char* deferredResolutionKindName(DeferredResolutionKind kind);
[[nodiscard]] std::string dump(const SemanticModel& model);

} // namespace joyeer::semantic

#endif