#include "compiler/codegen/llvm.h"
#include "compiler/codegen/linker.h"
#include "compiler/backend/backend.h"
#include "compiler/backend/ir_wire.h"
#include "compiler/ir/irlowering.h"
#include "compiler/frontend/lexparser.h"
#include "compiler/frontend/nameresolution.h"
#include "compiler/frontend/parser.h"
#include "compiler/frontend/sourcefile.h"
#include "compiler/frontend/typechecking.h"
#include "compiler/diagnostics/diagnostic.h"
#include "module_lowering_fixture.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

std::optional<std::string> blockLabel(std::string_view line) {
    if (line.empty() || line.front() == ' ') return std::nullopt;
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) return std::nullopt;
    return std::string(line.substr(0, colon + 1));
}

void expectPanicAttributes(const std::string& text) {
    std::smatch declaration;
    ASSERT_TRUE(std::regex_search(text, declaration,
            std::regex(R"(declare void @joyeer_panic\(i64\) #(\d+))"))) << text;
    const auto start = text.find("attributes #" + declaration[1].str() + " = {");
    ASSERT_NE(start, std::string::npos);
    const auto attributes = text.substr(start, text.find('\n', start) - start);
    EXPECT_NE(attributes.find("cold"), std::string::npos);
    EXPECT_NE(attributes.find("noreturn"), std::string::npos);
}

class LLVMBackendTest : public testing::Test {
protected:
    void emit(
            const std::string& text,
            bool carrySourceInfo = false,
            const joyeer::llvmbackend::EmitOptions& options = {}) {
        lexerDiagnostics.errors.clear();
        source = std::make_shared<SourceFile>(text);
        LexParser lexer(&lexerDiagnostics);
        lexer.parse(source);
        ASSERT_TRUE(lexerDiagnostics.errors.empty());

        joyeer::parser::Parser parser(source->tokens);
        const auto parsing = parser.parse();
        ASSERT_TRUE(parsing.succeeded()) << joyeer::parser::dump(parsing.diagnostics);

        const auto resolution = joyeer::semantic::NameResolver().resolve(parsing.root);
        ASSERT_TRUE(resolution.succeeded()) << joyeer::semantic::dump(resolution.diagnostics);

        const auto checking = joyeer::typing::TypeChecker().check(resolution.model);
        ASSERT_TRUE(checking.succeeded()) << joyeer::typing::dump(checking.diagnostics);

        const auto sourceInfo = carrySourceInfo
            ? std::optional<joyeer::ir::SourceInfo>(joyeer::ir::SourceInfo {
                "test.joyeer",
                "C:/joyeer-tests",
                static_cast<uint64_t>(source->content.size()),
                source->lineStarts,
            })
            : std::nullopt;
        const auto lowering = joyeer::lowering::Lowerer().lower(
            checking.model,
            "test.joyeer",
            sourceInfo);
        ASSERT_TRUE(lowering.succeeded()) << joyeer::lowering::dump(lowering.diagnostics);
        result = joyeer::llvmbackend::Emitter().emit(*lowering.module, options);
    }

    Diagnostics lexerDiagnostics;
    SourceFile::Ptr source;
    joyeer::llvmbackend::Result result;
};

class LLVMOwnedModuleTest : public LLVMBackendTest,
        public testing::WithParamInterface<std::optional<joyeer::DebugInfoFormat>> {};

TEST_P(LLVMOwnedModuleTest, CompilesWithoutTextAndPreservesPortableIR) {
    const auto format = GetParam();
    joyeer::llvmbackend::EmitOptions options;
    options.emitText = false;
    options.emitLineTables = format.has_value();
    options.emitVariables = format.has_value();
    if (format.has_value()) options.debugInfoFormat = *format;
    ASSERT_NO_FATAL_FAILURE(emit(
            "func calculate(left: Int, right: Int): Int {\n"
            "let sum = left + right\nreturn sum - left * right\n}\n"
            "func main() {\nlet text = \"answer\"\n"
            "var values = [calculate(left: 7, right: 6)]\n"
            "&values.append(element: 2)\n"
            "print(value: values[0])\n"
            "print(value: text)\n}\n",
            format.has_value(), options));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    ASSERT_NE(result.module, nullptr);
    EXPECT_TRUE(result.text.empty());
    EXPECT_TRUE(result.hasEntryPoint);
    auto module = result.module;
    result = {};

    struct Printed {
        std::string text;
        bool failed = false;
    };
    const auto collect = [](void* context, const char* text, size_t size) noexcept {
        auto& printed = *static_cast<Printed*>(context);
        try {
            printed.text.assign(text, size);
        } catch (...) {
            printed.failed = true;
        }
    };
    Printed before;
    ASSERT_EQ(joyeer_backend_print_module(module.get(), collect, &before),
            JOYEER_BACKEND_SUCCESS);
    ASSERT_FALSE(before.failed);
    ASSERT_FALSE(before.text.empty());
    EXPECT_EQ(before.text.find("target triple"), std::string::npos);
    if (format.has_value()) {
        EXPECT_NE(before.text.find("@llvm.dbg.declare"), std::string::npos);
    }

#ifdef _WIN32
    const auto process = GetCurrentProcessId();
#else
    const auto process = getpid();
#endif
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto directory = std::filesystem::temp_directory_path() /
            ("joyeer-memory-module-" + std::to_string(process) + "-" + std::to_string(nonce));
    ASSERT_TRUE(std::filesystem::create_directory(directory));
    struct Cleanup {
        std::filesystem::path directory;
        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
            EXPECT_FALSE(error) << error.message();
        }
    } cleanup {directory};
    for (const auto level : {JOYEER_BACKEND_O0, JOYEER_BACKEND_O1,
                            JOYEER_BACKEND_O2, JOYEER_BACKEND_O3}) {
        SCOPED_TRACE(level);
        const auto object = directory / ("object-" + std::to_string(level) + ".o");
        const auto encoded = object.u8string();
        const std::string path(encoded.begin(), encoded.end());
        const JoyeerBackendObjectOptions objectOptions {
            JOYEER_BACKEND_ABI_VERSION, sizeof(JoyeerBackendObjectOptions),
            "not LLVM assembly", 17, path.c_str(), static_cast<uint32_t>(level), module.get(),
        };
        ASSERT_EQ(joyeer_backend_emit_object(&objectOptions, nullptr, nullptr),
                JOYEER_BACKEND_SUCCESS);
        EXPECT_GT(std::filesystem::file_size(object), 0u);
        Printed after;
        ASSERT_EQ(joyeer_backend_print_module(module.get(), collect, &after),
                JOYEER_BACKEND_SUCCESS);
        ASSERT_FALSE(after.failed);
        EXPECT_EQ(after.text, before.text);
    }
}

INSTANTIATE_TEST_SUITE_P(InMemory, LLVMOwnedModuleTest, testing::Values(
        std::optional<joyeer::DebugInfoFormat> {},
        std::optional {joyeer::DebugInfoFormat::dwarf},
        std::optional {joyeer::DebugInfoFormat::codeView}),
        [](const testing::TestParamInfo<std::optional<joyeer::DebugInfoFormat>>& info) {
            if (!info.param.has_value()) return "NoDebug";
            return *info.param == joyeer::DebugInfoFormat::dwarf ? "Dwarf" : "CodeView";
        });

TEST(LLVMModuleConstructionTest, DoesNotRequireBasicBlocksInDefinitionOrder) {
    joyeer::ir::Module module;
    module.sourceName = "reordered-blocks.joyeer";
    module.types = {{0, "Int", joyeer::typing::TypeKind::integer}};
    joyeer::ir::Function function;
    function.id = 0;
    function.name = "answer";
    function.resultType = 0;
    function.returnsValue = true;
    function.entry = 0;
    joyeer::ir::BasicBlock entry {0, "entry"};
    entry.instructions = {
        {joyeer::ir::Opcode::literal,
         joyeer::ir::Value{0, 0, joyeer::ir::ValueCategory::value}, {}, {}, {}, {}, 42},
        {joyeer::ir::Opcode::branch, {}, {}, {1}},
    };
    joyeer::ir::BasicBlock exit {1, "exit"};
    exit.instructions = {{joyeer::ir::Opcode::ret, {}, {0}}};
    function.blocks = {exit, entry};
    module.functions.push_back(std::move(function));
    ASSERT_TRUE(joyeer::ir::Verifier().verify(module).succeeded());
    const auto result = joyeer::llvmbackend::Emitter().emit(module);
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("ret i64 42"), std::string::npos);
}

#ifdef _WIN32
TEST_F(LLVMBackendTest, EmbedsAsInvokerManifestForInstallerLikeOutputNames) {
    ASSERT_NO_FATAL_FAILURE(emit("func main() {}\n"));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    ASSERT_TRUE(result.hasEntryPoint);
    const auto directory = std::filesystem::temp_directory_path() /
        ("joyeer-uac-" + std::to_string(GetCurrentProcessId()) + "-" +
         std::to_string(GetTickCount64()));
    ASSERT_TRUE(std::filesystem::create_directory(directory));
    struct Cleanup {
        std::filesystem::path directory;
        ~Cleanup() {
            for (const auto* name : {"setup.exe", "update.exe"}) {
                std::error_code error;
                std::filesystem::remove(directory / name, error);
                EXPECT_FALSE(error) << error.message();
            }
            std::error_code error;
            std::filesystem::remove(directory, error);
            EXPECT_FALSE(error) << error.message();
        }
    } cleanup {directory};
    for (const auto* name : {"setup.exe", "update.exe"}) {
        SCOPED_TRACE(name);
        joyeer::native::LinkOptions options;
        options.runtimeLibrary = std::filesystem::u8path(JOYEER_TEST_RUNTIME_LIBRARY);
        options.outputFile = directory / name;
        const auto linked = joyeer::native::Linker().link(result.text, result.hasEntryPoint, options);
        ASSERT_TRUE(linked.succeeded()) << joyeer::native::dump(linked.diagnostics);
        const HMODULE image = LoadLibraryExW(options.outputFile.c_str(), nullptr,
            LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        ASSERT_NE(image, nullptr) << GetLastError();
        struct FreeImage {
            HMODULE image;
            ~FreeImage() { EXPECT_TRUE(FreeLibrary(image)); }
        } freeImage {image};
        const HRSRC resource = FindResourceW(image, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(24));
        ASSERT_NE(resource, nullptr) << GetLastError();
        const DWORD size = SizeofResource(image, resource);
        ASSERT_GT(size, 0u);
        const HGLOBAL loaded = LoadResource(image, resource);
        ASSERT_NE(loaded, nullptr) << GetLastError();
        const auto* data = static_cast<const char*>(LockResource(loaded));
        ASSERT_NE(data, nullptr);
        const std::string xml(data, size);
        const auto start = xml.find("<requestedExecutionLevel");
        ASSERT_NE(start, std::string::npos) << xml;
        const auto end = xml.find('>', start);
        ASSERT_NE(end, std::string::npos) << xml;
        const auto tag = xml.substr(start, end - start + 1);
        EXPECT_TRUE(std::regex_search(tag, std::regex(R"(\blevel\s*=\s*["']asInvoker["'])"))) << tag;
        EXPECT_TRUE(std::regex_search(tag, std::regex(R"(\buiAccess\s*=\s*["']false["'])"))) << tag;
    }
}
#endif

TEST_F(LLVMBackendTest, SourceLocationTransportDoesNotChangeLLVMWithoutDebugEmission) {
    const std::string text = R"JOYEER(func run() {
print(value: 42)
}
)JOYEER";
    emit(text);
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    const auto withoutLocations = result.text;

    emit(text, true);
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_EQ(result.text, withoutLocations);
}

TEST_F(LLVMBackendTest, EmitsCollidingGraphSymbolsAndOnlyRootMainAsEntry) {
    const auto lowered = joyeer::testing::lowerGraph(joyeer::testing::collidingGraphSources());
    ASSERT_TRUE(lowered.succeeded()) << joyeer::lowering::dump(lowered.diagnostics);
    result = joyeer::llvmbackend::Emitter().emit(*lowered.module);
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(result.hasEntryPoint);
    for (const auto& function : lowered.module->functions) {
        if (function.isExternal) continue;
        const auto linkage = "@joyeer_fn_" + std::to_string(function.id) + "(";
        EXPECT_NE(result.text.find(linkage), std::string::npos);
        if (function.name == "main" && function.isRootModule) {
            EXPECT_NE(result.text.find("call void " + linkage + ")"), std::string::npos);
        }
    }
    auto dependencyOnly = *lowered.module;
    for (auto& function : dependencyOnly.functions) function.isRootModule = false;
    result = joyeer::llvmbackend::Emitter().emit(dependencyOnly);
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_FALSE(result.hasEntryPoint);
    EXPECT_EQ(result.text.find("define i64 @joyeer_main("), std::string::npos);
}

TEST_F(LLVMBackendTest, RejectsMultiplePrivateRootMainCandidatesAcrossFiles) {
    const auto lowered = joyeer::testing::lowerGraph({
        { "app", "first.joyeer", "private func main() {}\n" },
        { "app", "second.joyeer", "private func main() {}\n" },
        { "dep", "library.joyeer", "func main(value: Int): Int { return value }\n" },
    });
    ASSERT_TRUE(lowered.succeeded()) << joyeer::lowering::dump(lowered.diagnostics);
    result = joyeer::llvmbackend::Emitter().emit(*lowered.module);
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].id, joyeer::llvmbackend::DiagnosticId::invalidEntryPoint);
    EXPECT_EQ(result.diagnostics[0].span.sourceId, 1u);
    EXPECT_NE(result.diagnostics[0].message.find("multiple"), std::string::npos);
    EXPECT_FALSE(result.hasEntryPoint);
}

TEST_F(LLVMBackendTest, DoesNotValidateDependencyMainAsEntry) {
    const auto lowered = joyeer::testing::lowerGraph({
        { "app", "main.joyeer", "func main() {}\n" },
        { "dep", "library.joyeer", "func main(value: Int): Int { return value }\n" },
    });
    ASSERT_TRUE(lowered.succeeded()) << joyeer::lowering::dump(lowered.diagnostics);
    result = joyeer::llvmbackend::Emitter().emit(*lowered.module);
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(result.hasEntryPoint);
}

TEST_F(LLVMBackendTest, EmitsRealFilesForGraphFunctionsScopesVariablesAndTypes) {
    const auto lowered = joyeer::testing::lowerGraph(joyeer::testing::collidingGraphSources());
    ASSERT_TRUE(lowered.succeeded()) << joyeer::lowering::dump(lowered.diagnostics);
    for (const auto format : { joyeer::DebugInfoFormat::dwarf, joyeer::DebugInfoFormat::codeView }) {
        result = joyeer::llvmbackend::Emitter().emit(
                *lowered.module,
                joyeer::llvmbackend::EmitOptions {
                    true, format, joyeer::OptimizationLevel::O0, true,
                });
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        const auto metadataLine = [this](const std::string& marker) {
            const auto found = result.text.find(marker);
            if (found == std::string::npos) return std::string();
            const auto start = result.text.rfind('\n', found);
            return result.text.substr(start + 1, result.text.find('\n', found) - start - 1);
        };
        const auto dependencyFile = metadataLine("!DIFile(filename: \"library.joyeer\"");
        ASSERT_FALSE(dependencyFile.empty());
        const auto fileReference = dependencyFile.substr(0, dependencyFile.find(" ="));
        EXPECT_NE(result.text.find("!DIFile(filename: \"main.joyeer\""), std::string::npos);
        EXPECT_NE(result.text.find("!DIFile(filename: \"other.joyeer\""), std::string::npos);
        const auto produce = metadataLine("!DISubprogram(name: \"produce\"");
        EXPECT_NE(produce.find("file: " + fileReference + ", line: 4"), std::string::npos);
        const auto scope = produce.substr(0, produce.find(" ="));
        const auto body = metadataLine("!DILexicalBlock(scope: " + scope);
        EXPECT_NE(body.find("file: " + fileReference + ", line: 4"), std::string::npos);
        EXPECT_NE(result.text.find("file: " + fileReference + ", line: 5, type:"),
                  std::string::npos);
        EXPECT_NE(result.text.find("name: \"Box\", file: " + fileReference), std::string::npos);
    }

}

TEST_F(LLVMBackendTest, WrapsCrossFileInstructionScopesForLineTablesAndFullDebug) {
    auto lowered = joyeer::testing::lowerGraph({
        { "app", "first.joyeer", "func main() {\nprint(value: 1)\n}\n" },
        { "app", "second.joyeer", "\n\nfunc other() {}\n" },
    });
    ASSERT_TRUE(lowered.succeeded()) << joyeer::lowering::dump(lowered.diagnostics);
    auto& main = *std::find_if(lowered.module->functions.begin(), lowered.module->functions.end(),
                             [](const auto& function) { return function.name == "main"; });
    for (auto& instruction : main.blocks.front().instructions) {
        if (instruction.opcode == joyeer::ir::Opcode::call) {
            instruction.debugLocation->span = SourceSpan { 2, 1, 1 };
        }
    }
    for (const auto full : { false, true }) {
        result = joyeer::llvmbackend::Emitter().emit(
                *lowered.module, joyeer::llvmbackend::EmitOptions {
                    true, joyeer::DebugInfoFormat::dwarf, joyeer::OptimizationLevel::O0, full,
                });
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        EXPECT_NE(result.text.find("!DILexicalBlockFile(scope:"), std::string::npos);
        EXPECT_NE(result.text.find("!DILocation(line: 3, column: 1,"), std::string::npos);
    }
}

TEST_F(LLVMBackendTest, ResolvesSparseReorderedFunctionAndDebugIdentities) {
    auto lowered = joyeer::testing::lowerGraph(joyeer::testing::collidingGraphSources());
    ASSERT_TRUE(lowered.succeeded()) << joyeer::lowering::dump(lowered.diagnostics);
    const auto remap = [](uint32_t id) { return id * 7 + 11; };
    const auto remapOptional = [&](std::optional<uint32_t>& id) {
        if (id.has_value()) id = remap(*id);
    };
    for (auto& function : lowered.module->functions) {
        function.id = remap(function.id);
        remapOptional(function.debugScope);
        if (function.debugLocation.has_value()) remapOptional(function.debugLocation->scope);
        for (auto& binding : function.entryDebugVariableBindings) binding.variable = remap(binding.variable);
        for (auto& block : function.blocks) {
            for (auto& instruction : block.instructions) {
                remapOptional(instruction.callee);
                if (instruction.debugLocation.has_value()) remapOptional(instruction.debugLocation->scope);
                for (auto& binding : instruction.debugVariableBindings) binding.variable = remap(binding.variable);
            }
        }
    }
    for (auto& scope : lowered.module->debugScopes) {
        scope.id = remap(scope.id);
        scope.function = remap(scope.function);
        remapOptional(scope.parent);
    }
    for (auto& variable : lowered.module->debugVariables) {
        variable.id = remap(variable.id);
        variable.function = remap(variable.function);
        variable.scope = remap(variable.scope);
    }
    std::reverse(lowered.module->functions.begin(), lowered.module->functions.end());
    std::reverse(lowered.module->debugScopes.begin(), lowered.module->debugScopes.end());
    std::reverse(lowered.module->debugVariables.begin(), lowered.module->debugVariables.end());
    ASSERT_TRUE(joyeer::ir::Verifier().verify(*lowered.module).succeeded());
    for (const auto format : {joyeer::DebugInfoFormat::dwarf, joyeer::DebugInfoFormat::codeView}) {
        result = joyeer::llvmbackend::Emitter().emit(*lowered.module, {
            true, format, joyeer::OptimizationLevel::O0, true,
        });
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        EXPECT_TRUE(result.hasEntryPoint);
        EXPECT_NE(result.text.find("!DILocalVariable("), std::string::npos);
        EXPECT_NE(result.text.find("!DILexicalBlock("), std::string::npos);
        EXPECT_NE(result.text.find("!DIFile(filename: \"library.joyeer\""), std::string::npos);
        for (const auto& function : lowered.module->functions) {
            if (!function.isExternal) {
                EXPECT_NE(result.text.find("@joyeer_fn_" + std::to_string(function.id) + "("),
                          std::string::npos);
            }
        }
    }
}

TEST_F(LLVMBackendTest, UnitConstantsDoNotAllocateOrStorePayloads) {
    emit("func run(): Void { return () }\n"
         "func complete(): Result<Void, String> { return .Ok(()) }\n");
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("define void @joyeer_fn_"), std::string::npos);
    EXPECT_EQ(result.text.find("load void"), std::string::npos);
    EXPECT_EQ(result.text.find("store void"), std::string::npos);
    EXPECT_EQ(result.text.find("store {}"), std::string::npos);
    EXPECT_EQ(result.text.find("load {}"), std::string::npos);
    const auto sourceStart = result.text.find("define void @joyeer_fn_");
    ASSERT_NE(sourceStart, std::string::npos);
    const auto sourceBodies = result.text.substr(sourceStart);
    EXPECT_EQ(sourceBodies.find("call void @joyeer_string_clone"), std::string::npos);
    const auto unitBody = sourceBodies.substr(0, sourceBodies.find("\n}"));
    EXPECT_EQ(unitBody.find("alloca"), std::string::npos);
    EXPECT_EQ(unitBody.find("call "), std::string::npos);
}

TEST_F(LLVMBackendTest, PreservesParameterlessEntryWithZeroStatus) {
    emit("func main(): Void { return () }\n");
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(result.hasEntryPoint);
    EXPECT_NE(result.text.find("define i32 @joyeer_main_uses_arguments()"), std::string::npos);
    EXPECT_NE(result.text.find("  ret i32 0\n"), std::string::npos);
    EXPECT_NE(result.text.find("define i64 @joyeer_main(ptr %args)"), std::string::npos);
    EXPECT_NE(result.text.find("  ret i64 0\n"), std::string::npos);
}

TEST_F(LLVMBackendTest, PassesBorrowedStringArgumentsAndReturnsFullStatus) {
    emit("func main(args values: [String]): Int { return values.count }\n");
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(result.hasEntryPoint);
    EXPECT_NE(result.text.find("  ret i32 1\n"), std::string::npos);
    EXPECT_TRUE(std::regex_search(result.text,
            std::regex(R"(%arguments = load %joyeer\.struct\.[0-9]+, ptr %args)")));
    EXPECT_NE(result.text.find("  %status = call i64 @joyeer_fn_"), std::string::npos);
    EXPECT_TRUE(std::regex_search(result.text,
            std::regex(R"(\(%joyeer\.struct\.[0-9]+ %arguments\)\n)")));
    EXPECT_NE(result.text.find("  ret i64 %status\n"), std::string::npos);

    emit("func main(args: borrowing [String]): Int { return args.count }\n");
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(result.hasEntryPoint);
}

TEST_F(LLVMBackendTest, RejectsOtherEntrySignatures) {
    for (const auto* source : {
                 "func main(): Int { return 0 }\n",
                 "func main(args: [String]) {}\n",
                 "func main(values: [String]): Int { return 0 }\n",
                 "func main(args: [Int]): Int { return 0 }\n",
                 "func main(args: consuming [String]): Int { return 0 }\n",
                 "func main(args: inout [String]): Int { return 0 }\n",
             }) {
        ASSERT_NO_FATAL_FAILURE(emit(source));
        ASSERT_EQ(result.diagnostics.size(), 1u) << source;
        EXPECT_EQ(
                result.diagnostics.front().id,
                joyeer::llvmbackend::DiagnosticId::invalidEntryPoint) << source;
    }
}

TEST_F(LLVMBackendTest, EmitsUnitStorageAndDebugTypesWithoutChangingVoidReturns) {
    emit("struct Completed { var value: Void }\n"
         "func identity(value: Void): Void { return value }\n"
         "func main() {\nlet value = identity(value: ())\n"
         "let completion = Completed(value: value)\n"
         "match completion.value { () => print(value: 42) }\n}\n",
         true,
         joyeer::llvmbackend::EmitOptions {
             true, joyeer::DebugInfoFormat::dwarf, joyeer::OptimizationLevel::O0, true,
         });
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("name: \"Void\""), std::string::npos);
    EXPECT_NE(result.text.find("define i64 @joyeer_main(ptr %args)"), std::string::npos);
    EXPECT_EQ(result.text.find("load void"), std::string::npos);
    EXPECT_EQ(result.text.find("store void"), std::string::npos);
}

TEST_F(LLVMBackendTest, UnitContainersKeepChecksWithoutUnitPayloadLoadsOrStores) {
    emit("func run(): Void {\n"
         "var values: [Void] = [()]\n&values.append(element: ())\n"
         "match values[0] { () => () }\n"
         "var entries: [String: Void] = [\"key\": ()]\n"
         "&entries[\"key\"] = ()\nmatch entries[\"key\"] { () => () }\n}\n");
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_EQ(result.text.find("load {}"), std::string::npos);
    EXPECT_EQ(result.text.find("store {}"), std::string::npos);
    EXPECT_NE(result.text.find("array index out of bounds"), std::string::npos);
    // The library dictionary's addressor calls the runtime lookup (decision 0027).
    EXPECT_NE(result.text.find("@joyeer_dictionary_at_abi(i64"), std::string::npos);
    EXPECT_NE(result.text.find("call void @joyeer_array_append_owned_abi"), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsDwarfLineTablesForSourceFunctionsAndInstructions) {
    emit(
            R"JOYEER(func run(input: consuming String) {
print(value: input)
}
)JOYEER",
            true,
            joyeer::llvmbackend::EmitOptions {
                true,
                joyeer::DebugInfoFormat::dwarf,
                joyeer::OptimizationLevel::O0,
            });

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("define void @joyeer_fn_"), std::string::npos);
    EXPECT_TRUE(std::regex_search(result.text, std::regex(R"(\) #[0-9]+ !dbg !)"))) << result.text;
    EXPECT_NE(result.text.find(", !dbg !"), std::string::npos);
    EXPECT_NE(result.text.find("!llvm.dbg.cu = !{"), std::string::npos);
    EXPECT_NE(result.text.find("emissionKind: LineTablesOnly"), std::string::npos);
    EXPECT_NE(result.text.find("!\"Dwarf Version\", i32 4"), std::string::npos);
    EXPECT_EQ(result.text.find("!\"CodeView\""), std::string::npos);
    EXPECT_NE(
            result.text.find(
                    "!DIFile(filename: \"test.joyeer\", directory: \"C:/joyeer-tests\")"),
            std::string::npos);
    EXPECT_NE(result.text.find("isOptimized: false"), std::string::npos);
    EXPECT_EQ(result.text.find("DISPFlagOptimized"), std::string::npos);
    EXPECT_NE(result.text.find("!DILocation(line: 2, column: 1"), std::string::npos);
    EXPECT_EQ(result.text.find("isImplicitCode: true"), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsOptimizedCodeViewLineTables) {
    emit(
            "func run() { print(value: 42) }\n",
            true,
            joyeer::llvmbackend::EmitOptions {
                true,
                joyeer::DebugInfoFormat::codeView,
                joyeer::OptimizationLevel::O2,
            });

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("!\"CodeView\", i32 1"), std::string::npos);
    EXPECT_EQ(result.text.find("!\"Dwarf Version\""), std::string::npos);
    EXPECT_NE(result.text.find("isOptimized: true"), std::string::npos);
    EXPECT_NE(result.text.find("DISPFlagOptimized"), std::string::npos);
}

TEST_F(LLVMBackendTest, RejectsLineTablesWithoutSourceInfo) {
    emit(
            "func run() { print(value: 42) }\n",
            false,
            joyeer::llvmbackend::EmitOptions { true });

    ASSERT_FALSE(result.succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
            result.diagnostics[0].id,
            joyeer::llvmbackend::DiagnosticId::invalidModule);
}

// A moved-from String is the zero value, and every owned String has a block, so the destroy helper tests `data`
// inline and calls the runtime only for a live String: dropping a moved-from String costs no call (decision 0027,
// stage 3 measurement; plan 0011).
TEST_F(LLVMBackendTest, StringDestroyHelperCallsTheRuntimeOnlyForANonNullBlock) {
    emit(
            R"JOYEER(func take(text: consuming String): Int { return 1 }
func main() {
let text = "value" + "!"
print(value: take(text: consume text))
}
)JOYEER",
            true,
            joyeer::llvmbackend::EmitOptions { false, joyeer::DebugInfoFormat::dwarf, joyeer::OptimizationLevel::O0 });

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    std::string helper;
    for (auto start = result.text.find("define internal void @joyeer_destroy_type_"); start != std::string::npos;
         start = result.text.find("define internal void @joyeer_destroy_type_", start + 1)) {
        const auto end = result.text.find("\n}\n", start);
        ASSERT_NE(end, std::string::npos);
        const auto body = result.text.substr(start, end - start);
        if (body.find("call void @joyeer_string_destroy_abi") != std::string::npos) helper = body;
    }
    ASSERT_FALSE(helper.empty()) << result.text;
    // The non-null edge leads to the runtime call; the null edge skips it.
    const auto test = helper.find("icmp ne ptr %data, null");
    const auto branch = helper.find(", label %release, label %done");
    const auto release = helper.find("\nrelease:");
    const auto call = helper.find("call void @joyeer_string_destroy_abi");
    const auto done = helper.find("\ndone:");
    ASSERT_NE(test, std::string::npos) << helper;
    ASSERT_NE(branch, std::string::npos) << helper;
    ASSERT_NE(release, std::string::npos) << helper;
    ASSERT_NE(done, std::string::npos) << helper;
    EXPECT_LT(test, branch) << helper;
    EXPECT_LT(branch, release) << helper;
    EXPECT_LT(release, call) << helper;
    EXPECT_LT(call, done) << helper;
}

TEST_F(LLVMBackendTest, KeepsHelperAndImplicitCleanupLocationsArtificial) {
    emit(
            R"JOYEER(func main() {
let text = "value"
print(value: text)
}
)JOYEER",
            true,
            joyeer::llvmbackend::EmitOptions {
                true,
                joyeer::DebugInfoFormat::dwarf,
                joyeer::OptimizationLevel::O0,
            });

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("define internal void @joyeer_destroy_type_"), std::string::npos);
    EXPECT_TRUE(std::regex_search(result.text, std::regex(R"(define i64 @joyeer_main\(ptr %args\) #[0-9]+ \{)")))
            << result.text;
    EXPECT_FALSE(std::regex_search(result.text, std::regex(R"(define i64 @joyeer_main\(ptr %args\)[^\n]*!dbg)")))
            << result.text;
    const auto helper = result.text.find("define internal void @joyeer_destroy_type_");
    const auto helperHeaderEnd = result.text.find('\n', helper);
    ASSERT_NE(helperHeaderEnd, std::string::npos);
    EXPECT_NE(
            result.text.substr(helper, helperHeaderEnd - helper).find("!dbg"),
            std::string::npos);
    EXPECT_NE(result.text.find("DIFlagArtificial"), std::string::npos);
    const auto cleanup = result.text.find("  call void @joyeer_destroy_type_");
    const auto cleanupEnd = result.text.find('\n', cleanup);
    ASSERT_NE(cleanup, std::string::npos);
    ASSERT_NE(cleanupEnd, std::string::npos);
    EXPECT_NE(
            result.text.substr(cleanup, cleanupEnd - cleanup).find("!dbg"),
            std::string::npos);
    EXPECT_NE(result.text.find("!DILocation(line: 0"), std::string::npos);
        const auto sourceFunction = result.text.find("define void @joyeer_fn_");
        const auto sourceFunctionEnd = result.text.find("\n}\n", sourceFunction);
        ASSERT_NE(sourceFunction, std::string::npos);
        ASSERT_NE(sourceFunctionEnd, std::string::npos);
        const auto functionText = result.text.substr(
            sourceFunction,
            sourceFunctionEnd - sourceFunction);
        EXPECT_NE(functionText.find("  ret void"), std::string::npos);
        EXPECT_EQ(functionText.find("  ret void, !dbg"), std::string::npos);
}

TEST_F(LLVMBackendTest, FallsBackToUnknownForOversizedColumns) {
    const std::string indent(65536, ' ');
    emit(
            "func run() {\n" + indent + "print(value: 42)\n}\n",
            true,
            joyeer::llvmbackend::EmitOptions {
                true,
                joyeer::DebugInfoFormat::dwarf,
                joyeer::OptimizationLevel::O0,
            });

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        EXPECT_TRUE(std::regex_search(result.text,
            std::regex(R"(!DILocation\(line: 2,( column: 0,)? scope:)")));
}

TEST_F(LLVMBackendTest, AnnotatesEveryInstructionExpandedFromAHighLevelOperation) {
    emit(
            R"JOYEER(func make(): [Int] {
return [1, 2]
}
)JOYEER",
            true,
            joyeer::llvmbackend::EmitOptions {
                true,
                joyeer::DebugInfoFormat::dwarf,
                joyeer::OptimizationLevel::O0,
            });

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    const auto functionStart = result.text.find("define %joyeer.struct.");
    ASSERT_NE(functionStart, std::string::npos);
    const auto functionEnd = result.text.find("\n}\n", functionStart);
    ASSERT_NE(functionEnd, std::string::npos);
    std::istringstream functionText(
            result.text.substr(functionStart, functionEnd - functionStart));
    std::string line;
    size_t instructionLines = 0;
    while (std::getline(functionText, line)) {
        if (!line.starts_with("  ")) continue;
        ++instructionLines;
        EXPECT_NE(line.find(", !dbg !"), std::string::npos) << line;
    }
    EXPECT_GT(instructionLines, 5u);
}

TEST_F(LLVMBackendTest, EmitsFullDebugScopesVariablesAndPhysicalTypes) {
    emit(
            R"JOYEER(func run(input: Int, target: inout Int) {
let value = input
if true {
let value = target
print(value: value)
}
&target = value
}
)JOYEER",
            true,
            joyeer::llvmbackend::EmitOptions {
                true,
                joyeer::DebugInfoFormat::dwarf,
                joyeer::OptimizationLevel::O0,
                true,
            });

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("emissionKind: FullDebug"), std::string::npos);
    EXPECT_NE(result.text.find("declare void @llvm.dbg.declare(metadata, metadata, metadata)"),
              std::string::npos);
    EXPECT_NE(result.text.find("call void @llvm.dbg.declare(metadata ptr %v"),
              std::string::npos);
    EXPECT_NE(result.text.find("!DILocalVariable(name: \"input\", arg: 1"),
              std::string::npos);
    EXPECT_NE(result.text.find("!DILocalVariable(name: \"target\", arg: 2"),
              std::string::npos);
    EXPECT_GE(std::count(
                      result.text.begin(),
                      result.text.end(),
                      '\n'),
              10);
    EXPECT_NE(result.text.find("!DILocalVariable(name: \"value\""),
              std::string::npos);
    EXPECT_NE(result.text.find("!DILexicalBlock("), std::string::npos);
    EXPECT_NE(result.text.find("!DIBasicType(name: \"Int\", size: 64"),
              std::string::npos);
    EXPECT_EQ(result.text.find("#dbg_declare"), std::string::npos);
}

TEST_F(LLVMBackendTest, KeepsLineTablesFreeOfVariableMetadata) {
    emit(
            "func run(value: Int) { print(value: value) }\n",
            true,
            joyeer::llvmbackend::EmitOptions {
                true,
                joyeer::DebugInfoFormat::dwarf,
                joyeer::OptimizationLevel::O0,
                false,
            });

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("emissionKind: LineTablesOnly"), std::string::npos);
    EXPECT_EQ(result.text.find("llvm.dbg.declare"), std::string::npos);
    EXPECT_EQ(result.text.find("DILocalVariable"), std::string::npos);
    EXPECT_EQ(result.text.find("DILexicalBlock"), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsPrimitiveFunctionsStackSlotsCallsAndControlFlow) {
    emit(R"JOYEER(func add(left: Int, right: Int): Int {
return left + right
}
func choose(flag: Bool, left: Int, right: Int): Int {
return if flag { add(left: left, right: right) } else { left * right }
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("define i64 @joyeer_fn_"), std::string::npos);
    EXPECT_NE(result.text.find("alloca i64"), std::string::npos);
    EXPECT_NE(result.text.find("call { i64, i1 } @llvm.sadd.with.overflow.i64"),
              std::string::npos);
    EXPECT_NE(result.text.find("call { i64, i1 } @llvm.smul.with.overflow.i64"),
              std::string::npos);
    EXPECT_NE(result.text.find("br i1 %"), std::string::npos);
    EXPECT_NE(result.text.find("ret i64"), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsCheckedArithmeticIntrinsicsAtEveryOptimizationLevel) {
    for (const auto level : { joyeer::OptimizationLevel::O0, joyeer::OptimizationLevel::O1,
                             joyeer::OptimizationLevel::O2, joyeer::OptimizationLevel::O3 }) {
        SCOPED_TRACE(static_cast<int>(level));
        joyeer::llvmbackend::EmitOptions options;
        options.optimizationLevel = level;
        ASSERT_NO_FATAL_FAILURE(emit(R"JOYEER(
func calculate(left: Int, right: Int): Int {
let sum = left + right
let difference = left - right
return sum * difference + left
}
)JOYEER", false, options));
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        for (const auto* name : { "sadd", "ssub", "smul" }) {
            EXPECT_NE(result.text.find(
                    "call { i64, i1 } @llvm." + std::string(name) + ".with.overflow.i64"),
                      std::string::npos);
        }
        EXPECT_EQ(result.text.find("@joyeer_checked_"), std::string::npos);
        EXPECT_EQ(result.text.find("add nsw"), std::string::npos);
        expectPanicAttributes(result.text);
        for (const auto* message : { "integer addition overflow\\00",
                                     "integer subtraction overflow\\00",
                                     "integer multiplication overflow\\00" }) {
            const auto first = result.text.find(message);
            ASSERT_NE(first, std::string::npos);
            EXPECT_EQ(result.text.find(message, first + 1), std::string::npos);
        }
        std::unordered_set<std::string> labels;
        std::istringstream lines(result.text);
        std::string line;
        while (std::getline(lines, line)) {
            if (line.starts_with("trap.") || line.starts_with("checked.")) {
                EXPECT_TRUE(labels.insert(line).second) << line;
            }
        }
        EXPECT_EQ(labels.size(), 8u);
    }
}

TEST(LLVMArithmeticBackendTest, GuardsDivisionAndRemainderAtEveryOptimizationLevel) {
    struct Operands {
        bool constants;
        int64_t left;
        int64_t right;
    };
    const auto minimum = std::numeric_limits<int64_t>::min();
    const auto maximum = std::numeric_limits<int64_t>::max();
    const Operands cases[] = {
        { false, 0, 0 },
        { true, 7, 3 },
        { true, -7, 3 },
        { true, 7, -3 },
        { true, -7, -3 },
        { true, 0, -1 },
        { true, minimum, 1 },
        { true, minimum, 3 },
        { true, minimum, minimum },
        { true, maximum, -1 },
        { true, maximum, minimum },
        { true, 0, 0 },
        { true, minimum, 0 },
        { true, maximum, 0 },
        { true, minimum, -1 },
    };
    for (const auto opcode : { joyeer::ir::Opcode::divide, joyeer::ir::Opcode::remainder }) {
        const std::string operation = opcode == joyeer::ir::Opcode::divide
            ? "division" : "remainder";
        const std::string llvmOpcode = opcode == joyeer::ir::Opcode::divide
            ? "sdiv" : "srem";
        SCOPED_TRACE(operation);
        for (const auto& values : cases) {
            SCOPED_TRACE(testing::Message() << values.constants << ": "
                                           << values.left << ", " << values.right);
            joyeer::ir::Module module;
            module.sourceName = "checked-arithmetic.joyeer";
            module.types = { { 0, "Int", joyeer::typing::TypeKind::integer } };
            joyeer::ir::Function function;
            function.id = 0;
            function.name = "calculate";
            function.resultType = 0;
            function.returnsValue = true;
            function.entry = 0;
            joyeer::ir::BasicBlock block { 0, "entry" };
            if (values.constants) {
                block.instructions = {
                    {
                        joyeer::ir::Opcode::literal,
                        joyeer::ir::Value { 0, 0, joyeer::ir::ValueCategory::value },
                        {}, {}, std::nullopt, std::nullopt, values.left,
                    },
                    {
                        joyeer::ir::Opcode::literal,
                        joyeer::ir::Value { 1, 0, joyeer::ir::ValueCategory::value },
                        {}, {}, std::nullopt, std::nullopt, values.right,
                    },
                };
            } else {
                function.parameters = {
                    { { 0, 0, joyeer::ir::ValueCategory::value }, std::nullopt, "left" },
                    { { 1, 0, joyeer::ir::ValueCategory::value }, std::nullopt, "right" },
                };
            }
            block.instructions.push_back({
                opcode,
                joyeer::ir::Value { 2, 0, joyeer::ir::ValueCategory::value },
                { 0, 1 },
            });
            block.instructions.push_back({
                joyeer::ir::Opcode::ret, std::nullopt, { 2 },
            });
            function.blocks.push_back(std::move(block));
            module.functions.push_back(std::move(function));
            const auto left = values.constants ? std::to_string(values.left) : "%v0";
            const auto right = values.constants ? std::to_string(values.right) : "%v1";
            for (const auto level : { joyeer::OptimizationLevel::O0,
                                     joyeer::OptimizationLevel::O1,
                                     joyeer::OptimizationLevel::O2,
                                     joyeer::OptimizationLevel::O3 }) {
                SCOPED_TRACE(static_cast<int>(level));
                joyeer::llvmbackend::EmitOptions options;
                options.optimizationLevel = level;
                const auto result = joyeer::llvmbackend::Emitter().emit(module, options);
                ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
                EXPECT_EQ(result.text.find("@joyeer_checked_"), std::string::npos);
                EXPECT_EQ(result.text.find("sdiv exact"), std::string::npos);
                expectPanicAttributes(result.text);
                for (const auto* failure : { " by zero", " overflow" }) {
                    EXPECT_NE(result.text.find("integer " + operation + failure + "\\00"),
                              std::string::npos);
                }

                const auto zero = result.text.find("icmp eq i64 " + right + ", 0\n");
                const auto minimumCheck = result.text.find(
                        "icmp eq i64 " + left + ", -9223372036854775808\n");
                const auto negativeOne = result.text.find("icmp eq i64 " + right + ", -1\n");
                const auto overflow = result.text.find(" = and i1 ");
                const auto arithmetic = result.text.find(
                        " = " + llvmOpcode + " i64 " + left + ", " + right + "\n");
                const auto firstContinuation = result.text.find("\nchecked.");
                ASSERT_NE(firstContinuation, std::string::npos);
                const auto secondContinuation = result.text.find(
                        "\nchecked.", firstContinuation + 1);
                ASSERT_NE(secondContinuation, std::string::npos);
                ASSERT_NE(zero, std::string::npos);
                ASSERT_NE(minimumCheck, std::string::npos);
                ASSERT_NE(negativeOne, std::string::npos);
                ASSERT_NE(overflow, std::string::npos);
                ASSERT_NE(arithmetic, std::string::npos);
                EXPECT_LT(zero, firstContinuation);
                EXPECT_LT(firstContinuation, minimumCheck);
                EXPECT_LT(minimumCheck, negativeOne);
                EXPECT_LT(negativeOne, overflow);
                EXPECT_LT(overflow, secondContinuation);
                EXPECT_LT(secondContinuation, arithmetic);

                std::istringstream lines(result.text.substr(0, arithmetic));
                std::string line;
                size_t branches = 0;
                size_t panicCalls = 0;
                size_t unreachable = 0;
                std::unordered_set<std::string> labels;
                while (std::getline(lines, line)) {
                    if (line.starts_with("  br i1 ")) ++branches;
                    if (line.starts_with("  call void @joyeer_panic(")) ++panicCalls;
                    if (line == "  unreachable") ++unreachable;
                    if (line.starts_with("trap.") || line.starts_with("checked.")) {
                        EXPECT_TRUE(labels.insert(line).second) << line;
                    }
                }
                EXPECT_EQ(branches, 2u);
                EXPECT_EQ(panicCalls, 2u);
                EXPECT_EQ(unreachable, 2u);
                EXPECT_EQ(labels.size(), 4u);
            }
        }
    }
}

TEST_F(LLVMBackendTest, PreservesDebugLocationsOnDivisionAndRemainderChecks) {
    for (const auto level : { joyeer::OptimizationLevel::O0, joyeer::OptimizationLevel::O3 }) {
        ASSERT_NO_FATAL_FAILURE(emit(
                R"JOYEER(func calculate(left: Int, right: Int): Int {
return left / right % right
}
)JOYEER",
                true,
                joyeer::llvmbackend::EmitOptions {
                    true, joyeer::DebugInfoFormat::dwarf, level, true,
                }));
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        std::istringstream lines(result.text);
        std::string line;
        size_t checkedInstructions = 0;
        size_t labels = 0;
        while (std::getline(lines, line)) {
            if (line.starts_with("trap.") || line.starts_with("checked.")) {
                ++labels;
                EXPECT_EQ(line.find("!dbg"), std::string::npos);
            }
            if (line.starts_with("  ") &&
                (line.find(" = icmp eq i64 ") != std::string::npos ||
                 line.find(" = and i1 ") != std::string::npos ||
                 line.find(" = sdiv i64 ") != std::string::npos ||
                 line.find(" = srem i64 ") != std::string::npos ||
                 line.find("@joyeer_panic") != std::string::npos ||
                 line.starts_with("  br i1 ") ||
                 line.starts_with("  unreachable"))) {
                ++checkedInstructions;
                EXPECT_NE(line.find(", !dbg !"), std::string::npos) << line;
            }
        }
        EXPECT_EQ(labels, 8u);
        // One of these is the String destroy helper's null-block branch.
        EXPECT_EQ(checkedInstructions, 23u);
    }
}

TEST_F(LLVMBackendTest, PreservesDebugLocationsOnExpandedSafetyChecks) {
    for (const auto level : { joyeer::OptimizationLevel::O0, joyeer::OptimizationLevel::O3 }) {
        ASSERT_NO_FATAL_FAILURE(emit(
                R"JOYEER(func read(values: [Int], index: Int): Int {
return values[index] + 1
}
)JOYEER",
                true,
                joyeer::llvmbackend::EmitOptions {
                    true, joyeer::DebugInfoFormat::dwarf, level, true,
                }));
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        std::istringstream lines(result.text);
        std::string line;
        size_t checkedInstructions = 0;
        size_t labels = 0;
        while (std::getline(lines, line)) {
            if (line.starts_with("trap.") || line.starts_with("checked.")) {
                ++labels;
                EXPECT_EQ(line.find("!dbg"), std::string::npos);
            }
            if (line.starts_with("  ") &&
                (line.find("@llvm.sadd.with.overflow") != std::string::npos ||
                 line.find("@joyeer_panic") != std::string::npos ||
                 line.find("getelementptr i64") != std::string::npos ||
                 line.starts_with("  br i1 ") ||
                 line.starts_with("  unreachable"))) {
                ++checkedInstructions;
                EXPECT_NE(line.find(", !dbg !"), std::string::npos) << line;
            }
        }
        EXPECT_EQ(labels, 2u);
        // One of these is the String destroy helper's null-block branch.
        EXPECT_EQ(checkedInstructions, 13u);
    }
}

TEST_F(LLVMBackendTest, SpecializesPrintAndStringRuntimeDeclarations) {
    emit(R"JOYEER(func run() {
print(value: 42)
print(value: true)
print(value: b'a')
print(value: "hello")
print(value: "left" + "right")
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("%joyeer.string = type { ptr, i64 }"), std::string::npos);
    EXPECT_NE(result.text.find("declare void @joyeer_print_int(i64)"), std::string::npos);
#if (defined(_M_ARM64) || defined(__aarch64__)) && !defined(__APPLE__)
    EXPECT_NE(result.text.find("declare void @joyeer_print_bool(i1)"), std::string::npos);
    EXPECT_NE(result.text.find("declare void @joyeer_print_byte(i8)"), std::string::npos);
#else
    EXPECT_NE(result.text.find("declare void @joyeer_print_bool(i1 zeroext)"), std::string::npos);
#if defined(_WIN32)
    EXPECT_NE(result.text.find("declare void @joyeer_print_byte(i8)"), std::string::npos);
#else
    EXPECT_NE(result.text.find("declare void @joyeer_print_byte(i8 zeroext)"), std::string::npos);
#endif
#endif
    EXPECT_NE(
            result.text.find("declare void @joyeer_print_string_abi(ptr, i64)"),
            std::string::npos);
    // The collections prelude's declaration (decision 0028 stage 3): the runtime export's Int words.
    EXPECT_NE(
            result.text.find("declare void @joyeer_string_concat_abi(i64, i64, i64, i64, i64)"),
            std::string::npos);
    EXPECT_NE(result.text.find("private unnamed_addr constant [5 x i8] c\"hello\""),
              std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsSignedAndUnsignedComparisons) {
    emit(R"JOYEER(func signed(left: Int, right: Int): Bool { return left < right }
func bytes(left: UInt8, right: UInt8): Bool { return left < right }
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("icmp slt i64"), std::string::npos);
    EXPECT_NE(result.text.find("icmp ult i8"), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsStructuresEnumsPayloadsAndPatternControlFlow) {
    emit(R"JOYEER(struct Box { var value: Int }
enum Choice { None, Some(Box), }
func read(choice: Choice): Int {
return match choice {
.None => 0,
.Some(box) => box.value,
}
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("%joyeer.struct."), std::string::npos);
    EXPECT_NE(result.text.find("%joyeer.enum."), std::string::npos);
    EXPECT_NE(result.text.find("extractvalue %joyeer.enum."), std::string::npos);
    EXPECT_NE(result.text.find("getelementptr inbounds %joyeer.struct."), std::string::npos);
    EXPECT_NE(result.text.find("pattern."), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsTypedArrayAccessAndDictionaryRuntimeAbi) {
    emit(R"JOYEER(func read(): Int {
let values: [Int] = [1, 2]
let lookup: [String: Int] = ["answer": 42]
print(value: values.count)
return values[0] + lookup["answer"]
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(std::regex_search(result.text,
            std::regex(R"(%joyeer\.struct\.[0-9]+ = type \{ i64, i64, i64 \})")));
    EXPECT_NE(result.text.find("@joyeer_array_create"), std::string::npos);
    EXPECT_NE(result.text.find("@joyeer_dictionary_create"), std::string::npos);
    EXPECT_EQ(result.text.find("@joyeer_array_at"), std::string::npos);
    EXPECT_NE(result.text.find("getelementptr i64, ptr"), std::string::npos);
    EXPECT_NE(result.text.find("array index out of bounds\\00"), std::string::npos);
    EXPECT_NE(result.text.find("@joyeer_dictionary_at"), std::string::npos);
    EXPECT_NE(result.text.find("getelementptr inbounds %joyeer.struct."), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsTypedArrayAddressesForPrimitiveAndAggregateElements) {
    ASSERT_NO_FATAL_FAILURE(emit(R"JOYEER(
struct Item { var number: Int }
struct Empty {}
enum Choice { None, Some(Int, String) }
func access(ints: inout [Int], bytes: inout [UInt8], flags: inout [Bool],
            items: inout [Item], empty: inout [Empty], choices: inout [Choice],
            strings: inout [String], nested: inout [[Int]], index: Int) {
&ints[index] = ints[index] + 1
&bytes[index] = b'x'
&flags[index] = true
&items[index] = Item(number: 42)
&empty[index] = Empty()
&choices[index] = .Some(7, "value")
&strings[index] = "replacement"
&nested[index] = [1, 2]
}
)JOYEER"));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_EQ(result.text.find("@joyeer_array_at"), std::string::npos);
    for (const auto* elementType : { "i64", "i8", "i1", "%joyeer.string" }) {
        EXPECT_NE(result.text.find("getelementptr " + std::string(elementType) + ", ptr"),
                  std::string::npos);
    }
    EXPECT_NE(result.text.find("getelementptr %joyeer.struct."), std::string::npos);
    EXPECT_NE(result.text.find("getelementptr %joyeer.enum."), std::string::npos);
    EXPECT_NE(result.text.find("icmp slt i64"), std::string::npos);
    EXPECT_NE(result.text.find("icmp sge i64"), std::string::npos);
    EXPECT_NE(result.text.find("call void @joyeer_destroy_type_"), std::string::npos);
}

// A String byte read calls the collections prelude's `string_byte` role (decision 0028 stage 3), which the backend
// marks `alwaysinline`, from the read's own source location: once inlined, its `string index out of bounds` panic is
// reported in the prelude, inlined at the read. Its projections lower to no call.
TEST_F(LLVMBackendTest, StringByteReadsCallTheInlinedPreludeFromTheirLocation) {
    ASSERT_NO_FATAL_FAILURE(emit("func last(text: String): UInt8 {\n"
                                 "    return text[text.count - 1]\n"
                                 "}\n",
                                 true, { true, joyeer::DebugInfoFormat::dwarf, joyeer::OptimizationLevel::O0, true }));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_EQ(result.text.find("joyeer_intrinsic_string"), std::string::npos) << result.text;
    std::smatch read;
    ASSERT_TRUE(std::regex_search(result.text, read,
            std::regex(R"(call i8 @(joyeer_fn_[0-9]+)\(%joyeer\.string %[A-Za-z0-9_.]+, i64 %[A-Za-z0-9_.]+\).*!dbg (![0-9]+))")))
            << result.text;
    const auto callee = read[1].str();
    std::smatch location;
    ASSERT_TRUE(std::regex_search(result.text, location,
            std::regex("\n" + read[2].str() + R"( = !DILocation\(line: ([0-9]+), column: ([0-9]+))")))
            << result.text;
    EXPECT_EQ(location[1].str(), "2");
    EXPECT_EQ(location[2].str(), "12");
    std::smatch definition;
    ASSERT_TRUE(std::regex_search(result.text, definition,
            std::regex("define internal i8 @" + callee + R"(\([^)]*\) (#[0-9]+))")))
            << result.text;
    EXPECT_NE(result.text.find("attributes " + definition[1].str() + " = { alwaysinline nounwind uwtable }"),
            std::string::npos)
            << result.text;
    EXPECT_NE(result.text.find("c\"string index out of bounds\\00\""), std::string::npos) << result.text;
}

// The attribute set of each function definition in emitted LLVM text, keyed by the function's name.
std::vector<std::pair<std::string, std::string>> definitionAttributes(const std::string& text) {
    std::vector<std::pair<std::string, std::string>> definitions;
    const std::regex define(R"(\ndefine [^\n]*@([A-Za-z0-9_.]+)\([^\n]*\)([^\n{]*)\{)");
    for (std::sregex_iterator match(text.begin(), text.end(), define), end; match != end; ++match) {
        std::smatch group;
        const auto suffix = (*match)[2].str();
        std::string attributes;
        if (std::regex_search(suffix, group, std::regex(R"(#([0-9]+))"))) {
            const auto start = text.find("\nattributes #" + group[1].str() + " = {");
            if (start != std::string::npos) attributes = text.substr(start, text.find('\n', start + 1) - start);
        }
        definitions.emplace_back((*match)[1].str(), attributes);
    }
    return definitions;
}

// A panic ends the process and nothing unwinds (spec §8), so every function the backend defines, generated
// ownership helpers and the entry wrapper included, is `nounwind`. Each keeps an asynchronous unwind table, so
// debuggers, profilers and crash dumps can still walk the stack.
TEST_F(LLVMBackendTest, MarksEveryDefinedFunctionNounwindWithAsyncUnwindTables) {
    for (const auto level : { joyeer::OptimizationLevel::O0, joyeer::OptimizationLevel::O2 }) {
        SCOPED_TRACE(static_cast<int>(level));
        ASSERT_NO_FATAL_FAILURE(emit(R"JOYEER(struct Box {
    var text: String
}
func wrap(text: String): Box {
    return Box(text: text)
}
func main() {
    let box = wrap(text: "boxed")
    print(value: box.text)
}
)JOYEER", false, { false, joyeer::DebugInfoFormat::dwarf, level }));
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        const auto definitions = definitionAttributes(result.text);
        ASSERT_FALSE(definitions.empty()) << result.text;
        bool sawOwnershipHelper = false;
        bool sawEntryWrapper = false;
        for (const auto& [name, attributes] : definitions) {
            sawOwnershipHelper |= name.rfind("joyeer_destroy_type_", 0) == 0;
            sawEntryWrapper |= name == "joyeer_main";
            EXPECT_NE(attributes.find(" nounwind"), std::string::npos) << name << ": " << attributes;
            EXPECT_NE(attributes.find(" uwtable"), std::string::npos) << name << ": " << attributes;
            EXPECT_EQ(attributes.find("uwtable(sync)"), std::string::npos) << name << ": " << attributes;
        }
        if (level == joyeer::OptimizationLevel::O0) {
            EXPECT_TRUE(sawOwnershipHelper) << result.text;
            EXPECT_TRUE(sawEntryWrapper) << result.text;
        }
    }
}

// The Law of Exclusivity (spec §4.4) gives an `inout` or `initializing` argument, a `mutating` receiver and a deinit's
// value the only access to their storage for the whole call, so the parameter is `noalias`. Borrowed values arrive as
// SSA values and get no pointer attribute. Imported C functions are not `nounwind`.
TEST_F(LLVMBackendTest, MarksExclusiveAddressParametersNoalias) {
    ASSERT_NO_FATAL_FAILURE(emit(R"JOYEER(struct Point {
    var x: Int
    var y: Int
    mutating func bump(amount: UInt8) {
        &self.x = self.x + (amount as Int)
    }
}
struct Guard {
    var id: Int
    deinit() {
        print(value: self.id)
    }
}
func shift(point: inout Point, by: Int) {
    &point.x = point.x + by
}
func reset(out: initializing Point) {
    &out = Point(x: 0, y: 0)
}
func length(point: Point): Int {
    return point.x + point.y
}
func main() {
    var point: Point
    reset(out: &point)
    shift(point: &point, by: 2)
    &point.bump(amount: 3)
    print(value: length(point: point))
    let guard = Guard(id: 7)
}
)JOYEER", false, { false, joyeer::DebugInfoFormat::dwarf, joyeer::OptimizationLevel::O0 }));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    // The definition line of the function a call matching `call` (one capture: the callee) reaches.
    const auto definitionOf = [&](const std::string& text, const std::string& call) -> std::string {
        std::smatch found;
        if (!std::regex_search(text, found, std::regex(call))) return {};
        std::smatch line;
        if (!std::regex_search(result.text, line,
                    std::regex(R"(\ndefine [^\n]*@)" + found[1].str() + R"(\([^\n]*)"))) {
            return {};
        }
        return line[0].str();
    };
    const auto shift = definitionOf(result.text, R"(call void @(joyeer_fn_[0-9]+)\(ptr (?:noalias )?%[A-Za-z0-9_.]+, i64 2\))");
    EXPECT_TRUE(std::regex_search(shift, std::regex(R"(\(ptr noalias %[A-Za-z0-9_.]+, i64 %[A-Za-z0-9_.]+\))")))
            << shift << "\n" << result.text;
    const auto bump = definitionOf(result.text, R"(call void @(joyeer_fn_[0-9]+)\(ptr (?:noalias )?%[A-Za-z0-9_.]+, i8 3\))");
    EXPECT_TRUE(std::regex_search(bump, std::regex(R"(\(ptr noalias %[A-Za-z0-9_.]+, i8 %[A-Za-z0-9_.]+\))")))
            << bump << "\n" << result.text;
    const auto reset = definitionOf(result.text, R"(call void @(joyeer_fn_[0-9]+)\(ptr (?:noalias )?%v[0-9]+\) #)");
    EXPECT_TRUE(std::regex_search(reset, std::regex(R"(\(ptr noalias %[A-Za-z0-9_.]+\))")))
            << reset << "\n" << result.text;
    const auto length = definitionOf(result.text, R"(call i64 @(joyeer_fn_[0-9]+)\(%joyeer\.struct)");
    EXPECT_TRUE(std::regex_search(length, std::regex(R"(\(%joyeer\.struct\.[0-9]+ %[A-Za-z0-9_.]+\))")))
            << length << "\n" << result.text;
    // The destroy helper of Guard calls its deinit with the value's address.
    const auto deinit = definitionOf(result.text, R"(call void @(joyeer_fn_[0-9]+)\(ptr %value\))");
    EXPECT_TRUE(std::regex_search(deinit, std::regex(R"(\(ptr noalias %[A-Za-z0-9_.]+\))")))
            << deinit << "\n" << result.text;
    // The C print import keeps its own attributes: no `nounwind`.
    std::smatch print;
    ASSERT_TRUE(std::regex_search(result.text, print,
            std::regex(R"(\ndeclare void @joyeer_print_[a-z0-9_]+\(i64\)( #[0-9]+)?)")))
            << result.text;
    if (print[1].matched) {
        const auto group = print[1].str().substr(1);
        const auto start = result.text.find("\nattributes " + group + " = {");
        ASSERT_NE(start, std::string::npos);
        EXPECT_EQ(result.text.substr(start, result.text.find('\n', start + 1) - start).find("nounwind"),
                std::string::npos) << result.text;
    }
}

TEST_F(LLVMBackendTest, EmitsStringUtf8AsOwnedByteArray) {
    emit(R"JOYEER(func bytes(text: String): [UInt8] {
return text.utf8()
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(
            result.text.find(
                    "declare void @joyeer_array_create_owned_abi(i64, i64, i64, i64, i64, i64)"),
            std::string::npos);
    // The library array's `string_utf8` method on an inert zero `[UInt8]` (decision 0028 stage 3) passes the
    // String's data address and byte count, and one byte per element.
    EXPECT_TRUE(std::regex_search(result.text, std::regex(
            R"(call %joyeer\.struct\.[0-9]+ @joyeer_fn_[0-9]+\(%joyeer\.struct\.[0-9]+ %v[0-9]+, %joyeer\.string %v[0-9]+\))")))
            << result.text;
    EXPECT_NE(result.text.find("ptrtoint (ptr getelementptr (i8, ptr null, i32 1) to i64), i64 %"), std::string::npos)
            << result.text;
}

TEST_F(LLVMBackendTest, EmitsMutatingArrayAppendRuntimeAbi) {
    emit(R"JOYEER(func build(): [String] {
var values: [String] = []
&values.append(element: "first")
let second = "second"
&values.append(element: second)
return values
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(
            result.text.find("declare void @joyeer_array_append_owned_abi(i64, i64)"),
            std::string::npos);
    EXPECT_NE(
            result.text.find("call void @joyeer_array_append_owned_abi(i64"),
            std::string::npos);
    EXPECT_NE(result.text.find("call void @joyeer_clone_type_"), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsDictionaryInsertAndUpdateRuntimeAbi) {
    emit(R"JOYEER(func build(): [String: String] {
var lookup: [String: String] = [:]
&lookup["key"] = "first"
let key = "key"
let value = "second"
&lookup[key] = value
return lookup
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    // The library's `dict_set` passes the handle's address and the moved key and value as Int addresses.
    EXPECT_NE(
            result.text.find(
                    "declare void @joyeer_dictionary_set_owned_abi(i64, i64, i64)"),
            std::string::npos);
    EXPECT_NE(
            result.text.find("call void @joyeer_dictionary_set_owned_abi(i64"),
            std::string::npos);
    EXPECT_NE(result.text.find("call void @joyeer_clone_type_"), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsNontrappingDictionaryGetForEveryKeyKind) {
    ASSERT_NO_FATAL_FAILURE(emit(R"JOYEER(
func integers(values: borrowing [Int: Int], key: Int): Int? {
return values.get(key: key)
}
func booleans(values: borrowing [Bool: Int], key: Bool): Int? {
return values.get(key: key)
}
func bytes(values: borrowing [UInt8: Int], key: UInt8): Int? {
return values.get(key: key)
}
func strings(values: borrowing [String: Int], key: borrowing String): Int? {
return values.get(key: key)
}
)JOYEER"));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    // The library's `get` (decision 0027): one non-trapping lookup per key type, with the key's size.
    EXPECT_NE(result.text.find("declare i64 @joyeer_dictionary_find_abi(i64, i64, i64, i64, i32)"),
              std::string::npos);
    std::istringstream lines(result.text);
    std::string line;
    size_t lookups = 0;
    while (std::getline(lines, line)) {
        if (line.find("call i64 @joyeer_dictionary_find_abi") != std::string::npos) ++lookups;
    }
    EXPECT_EQ(lookups, 4u);
    for (const auto* keySize : { "getelementptr (i64, ptr null, i32 1)", "getelementptr (i1, ptr null, i32 1)",
                                 "getelementptr (i8, ptr null, i32 1)",
                                 "getelementptr (%joyeer.string, ptr null, i32 1)" }) {
        EXPECT_NE(result.text.find(keySize), std::string::npos) << keySize;
    }
}

// Since the dictionary switch (decision 0027) `get` is the library's `dict_get` method: a lookup, then `clone_at` of the
// found value.
TEST_F(LLVMBackendTest, LibraryDictionaryGetLooksUpWithDebugLocationsAndNoUnitPayloadAccess) {
    ASSERT_NO_FATAL_FAILURE(emit(
            "func text(values: borrowing [Int: String], key: Int): String? {\n"
            "return values.get(key: key)\n}\n"
            "func unit(values: borrowing [Int: Void], key: Int): Void? {\n"
            "return values.get(key: key)\n}\n",
            true,
            joyeer::llvmbackend::EmitOptions {
                true, joyeer::DebugInfoFormat::dwarf, joyeer::OptimizationLevel::O0, true,
            }));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_EQ(result.text.find("load {}"), std::string::npos);
    EXPECT_EQ(result.text.find("store {}"), std::string::npos);
    std::istringstream lines(result.text);
    std::string line;
    size_t lookups = 0;
    while (std::getline(lines, line)) {
        if (line.find("call i64 @joyeer_dictionary_find_abi") == std::string::npos) continue;
        ++lookups;
        EXPECT_NE(line.find(", !dbg !"), std::string::npos) << line;
    }
    EXPECT_EQ(lookups, 2u);
}

TEST_F(LLVMBackendTest, EmitsZeroInitializationForDeferredOwnedStorage) {
    emit(R"JOYEER(func value(): String {
var text: String
text = "ready"
return text
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(
            result.text.find("store %joyeer.string zeroinitializer, ptr"),
            std::string::npos);
}

TEST_F(LLVMBackendTest, GuardsInactivePayloadTestsWithTagBranches) {
    ASSERT_NO_FATAL_FAILURE(emit(R"JOYEER(
enum Value { Number(Int, Int), Text(String) }
enum Nested { Wrap(Value), Empty }
func classify(value: Nested): Int {
return match value {
.Wrap(.Text("x")) => 1,
.Wrap(.Text(_)) => 2,
.Wrap(.Number(_, _)) => 3,
.Empty => 4,
}
}
)JOYEER"));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_EQ(result.text.find(" = and i1 "), std::string::npos);
    size_t payloadBranches = 0;
    std::istringstream lines(result.text);
    std::string line;
    std::string label;
    while (std::getline(lines, line)) {
        if (const auto parsedLabel = blockLabel(line)) label = *parsedLabel;
        if (line.find("br i1 ") != std::string::npos &&
            line.find("label %pattern.payload.") != std::string::npos) {
            ++payloadBranches;
        }
        if (line.find("call i1 @joyeer_string_equal_abi") != std::string::npos) {
            EXPECT_TRUE(label.starts_with("pattern.payload.")) << line;
        }
    }
    EXPECT_GE(payloadBranches, 2u);
}

TEST_F(LLVMBackendTest, HoistsLocalAndScratchAllocationsButNotDebugDeclarations) {
    ASSERT_NO_FATAL_FAILURE(emit(
            R"JOYEER(func main() {
var index = 0
while index < 2 {
let text = "a" + "b"
let values = [text]
let lookup = ["key": values[0]]
let optional: String? = .Some(lookup["key"])
print(value: match optional { .Some(value) => value, .None => "" })
index = index + values.count
}
}
)JOYEER",
            true,
            joyeer::llvmbackend::EmitOptions {
                true, joyeer::DebugInfoFormat::dwarf, joyeer::OptimizationLevel::O0, true,
            }));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    std::istringstream lines(result.text);
    std::string line;
    std::string label;
    size_t allocations = 0;
    size_t debugDeclarations = 0;
    while (std::getline(lines, line)) {
        if (const auto parsedLabel = blockLabel(line)) label = *parsedLabel;
        if (line.find(" = alloca ") != std::string::npos) {
            ++allocations;
            EXPECT_EQ(label, "entry:") << line;
        }
        if (line.find("call void @llvm.dbg.declare") != std::string::npos) {
            ++debugDeclarations;
            EXPECT_NE(label, "entry:") << line;
        }
    }
    EXPECT_GT(allocations, 6u);
    EXPECT_GT(debugDeclarations, 0u);
}

TEST_F(LLVMBackendTest, SeparatesConcreteBuiltinEnumCaseIdentities) {
    ASSERT_NO_FATAL_FAILURE(emit(R"JOYEER(func main() {
let integer: Int? = .Some(42)
let text: String? = .Some("hello")
let first: Result<Int, String> = .Ok(7)
let second: Result<String, Int> = .Err(9)
print(value: match integer { .Some(value) => value, .None => 0 })
print(value: match text { .Some(value) => value, .None => "" })
print(value: match first { .Ok(value) => value, .Err(_) => 0 })
print(value: match second { .Ok(_) => 0, .Err(code) => code })
}
)JOYEER"));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(result.hasEntryPoint);
    EXPECT_NE(result.text.find("define void @joyeer_fn_"), std::string::npos);
    EXPECT_NE(result.text.find("define i64 @joyeer_main(ptr %args)"), std::string::npos);
    EXPECT_NE(result.text.find("call void @joyeer_print_int"), std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsExplicitByteConversions) {
    emit(R"JOYEER(func convert(value: UInt8): String {
print(value: byteToInt(value: value))
return byteToString(value: value)
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("zext i8"), std::string::npos);
    EXPECT_NE(
            result.text.find("declare void @joyeer_byte_to_string_abi(ptr, i8"),
            std::string::npos);
    EXPECT_NE(
            result.text.find("call void @joyeer_byte_to_string_abi(ptr"),
            std::string::npos);
}

TEST_F(LLVMBackendTest, EmitsSourceLevelConsumingTransfers) {
    emit(R"JOYEER(func take(value: consuming String): String {
&value = value + "!"
return value
}
func run(): String {
var text = "first"
let moved = take(value: consume text)
text = "second"
return moved
}
)JOYEER");

    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(
            result.text.find("store %joyeer.string zeroinitializer, ptr"),
            std::string::npos);
    EXPECT_NE(
            result.text.find("call void @joyeer_destroy_type_"),
            std::string::npos);
}

TEST(LLVMOwnershipBackendTest, EmitsRecursiveOwnershipHelpersAndOperations) {
    joyeer::ir::Module module;
    module.sourceName = "ownership.joyeer";
    module.types = {
        joyeer::ir::TypeName {
            0,
            "Void",
            joyeer::typing::TypeKind::voidType,
        },
        joyeer::ir::TypeName {
            1,
            "String",
            joyeer::typing::TypeKind::string,
        },
    };
    joyeer::ir::Function function;
    function.id = 0;
    function.name = "ownership";
    function.resultType = 0;
    function.entry = 0;
    function.blocks = {
        joyeer::ir::BasicBlock {
            0,
            "entry",
            {
                joyeer::ir::Instruction {
                    joyeer::ir::Opcode::stringConstant,
                    joyeer::ir::Value { 0, 1, joyeer::ir::ValueCategory::value },
                    {}, {}, std::nullopt, std::nullopt, 0, "text",
                },
                joyeer::ir::Instruction {
                    joyeer::ir::Opcode::copyValue,
                    joyeer::ir::Value { 1, 1, joyeer::ir::ValueCategory::value },
                    { 0 },
                },
                joyeer::ir::Instruction {
                    joyeer::ir::Opcode::stackAllocate,
                    joyeer::ir::Value { 2, 1, joyeer::ir::ValueCategory::address },
                },
                joyeer::ir::Instruction {
                    joyeer::ir::Opcode::store,
                    std::nullopt,
                    { 1, 2 },
                },
                joyeer::ir::Instruction {
                    joyeer::ir::Opcode::take,
                    joyeer::ir::Value { 3, 1, joyeer::ir::ValueCategory::value },
                    { 2 },
                },
                joyeer::ir::Instruction {
                    joyeer::ir::Opcode::stackAllocate,
                    joyeer::ir::Value { 4, 1, joyeer::ir::ValueCategory::address },
                },
                joyeer::ir::Instruction {
                    joyeer::ir::Opcode::store,
                    std::nullopt,
                    { 3, 4 },
                },
                joyeer::ir::Instruction {
                    joyeer::ir::Opcode::destroy,
                    std::nullopt,
                    { 4 },
                },
                joyeer::ir::Instruction { joyeer::ir::Opcode::ret },
            },
        },
    };
    module.functions.push_back(std::move(function));

    const auto result = joyeer::llvmbackend::Emitter().emit(module);
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_NE(result.text.find("define internal void @joyeer_clone_type_1"), std::string::npos);
    EXPECT_NE(result.text.find("define internal void @joyeer_destroy_type_1"), std::string::npos);
    EXPECT_NE(result.text.find("call void @joyeer_clone_type_1"), std::string::npos);
    EXPECT_NE(result.text.find("call void @joyeer_destroy_type_1"), std::string::npos);
    EXPECT_NE(result.text.find("store %joyeer.string zeroinitializer"), std::string::npos);
}

// Function values (decision 0020): a call through a value is one indirect call, and it can only agree
// with the callee because every Joyeer function definition carries no calling convention or attribute
// beyond what its type implies: `noalias` on each address parameter and `nounwind`, both repeated at the
// indirect call, plus the definition-only `uwtable`.
TEST_F(LLVMBackendTest, CallsThroughFunctionValuesAreOneIndirectCall) {
    emit("func square(value: Int): Int { return value * value }\n"
         "func bump(count: inout Int) { &count = count + 1 }\n"
         "func run(): Int {\n"
         "    let f = square\n"
         "    let g = bump\n"
         "    var n = f(3)\n"
         "    g(&n)\n"
         "    return n\n"
         "}\n");
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(std::regex_search(result.text, std::regex(R"(call i64 %[A-Za-z0-9_.]+\(i64 )")))
            << result.text;
    std::smatch indirect;
    ASSERT_TRUE(std::regex_search(result.text, indirect,
            std::regex(R"(call void %[A-Za-z0-9_.]+\(ptr noalias %[A-Za-z0-9_.]+\) (#[0-9]+))")))
            << result.text;
    EXPECT_NE(result.text.find("attributes " + indirect[1].str() + " = { nounwind }"), std::string::npos)
            << result.text;
    std::istringstream lines(result.text);
    std::string line;
    const std::regex plainDefinition(
            R"(^define (internal )?[a-z0-9{}, %.\[\]]+ @joyeer_fn_[0-9]+\(((ptr noalias|[a-z0-9{}.%\[\]]+) %[A-Za-z0-9_.]+(, )?)*\) (#[0-9]+) \{$)");
    size_t definitions = 0;
    while (std::getline(lines, line)) {
        if (line.rfind("define", 0) != 0 || line.find("@joyeer_fn_") == std::string::npos) continue;
        ++definitions;
        std::smatch definition;
        ASSERT_TRUE(std::regex_match(line, definition, plainDefinition)) << line;
        EXPECT_NE(result.text.find("attributes " + definition[5].str() + " = { nounwind uwtable }"),
                std::string::npos) << line;
    }
    EXPECT_GE(definitions, 3u);
}

TEST_F(LLVMBackendTest, GenericInstanceNamesAndConcreteDebugTypesSurviveTheBackendWire) {
    for (const auto format : {joyeer::DebugInfoFormat::dwarf, joyeer::DebugInfoFormat::codeView}) {
        emit("func identity<T>(value: consuming T): T { return value }\n"
             "func run(): String { return identity(value: consume \"hello\") }\n",
             true, {true, format, joyeer::OptimizationLevel::O0, true});
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        EXPECT_NE(result.text.find("name: \"identity<String>\""), std::string::npos) << result.text;
        EXPECT_NE(result.text.find("name: \"value\""), std::string::npos);
        EXPECT_NE(result.text.find("name: \"String\""), std::string::npos);
    }
}

// Floating `compare` is ordered for every predicate except `ne`, which is true for NaN (decision 0028).
TEST(LLVMCompareTest, FloatingPredicatesAreOrderedExceptNotEqual) {
    const std::vector<std::pair<joyeer::ir::ComparePredicate, std::string>> predicates = {
        { joyeer::ir::ComparePredicate::less, "fcmp olt double %v0, %v1" },
        { joyeer::ir::ComparePredicate::lessEqual, "fcmp ole double %v0, %v1" },
        { joyeer::ir::ComparePredicate::greater, "fcmp ogt double %v0, %v1" },
        { joyeer::ir::ComparePredicate::greaterEqual, "fcmp oge double %v0, %v1" },
        { joyeer::ir::ComparePredicate::equal, "fcmp oeq double %v0, %v1" },
        { joyeer::ir::ComparePredicate::notEqual, "fcmp une double %v0, %v1" },
    };
    for (const auto& [predicate, expected] : predicates) {
        SCOPED_TRACE(expected);
        joyeer::ir::Module module;
        module.sourceName = "floating-compare.joyeer";
        module.types = {
            { 0, "Float64", joyeer::typing::TypeKind::float64 },
            { 1, "Bool", joyeer::typing::TypeKind::boolean },
        };
        joyeer::ir::Function function;
        function.id = 0;
        function.name = "compare";
        function.resultType = 1;
        function.returnsValue = true;
        function.entry = 0;
        function.parameters = {
            { { 0, 0, joyeer::ir::ValueCategory::value }, std::nullopt, "left" },
            { { 1, 0, joyeer::ir::ValueCategory::value }, std::nullopt, "right" },
        };
        joyeer::ir::BasicBlock block { 0, "entry" };
        joyeer::ir::Instruction compare { joyeer::ir::Opcode::compare,
                                          joyeer::ir::Value { 2, 1, joyeer::ir::ValueCategory::value }, { 0, 1 } };
        compare.modifier = static_cast<uint8_t>(predicate);
        block.instructions.push_back(compare);
        block.instructions.push_back({ joyeer::ir::Opcode::ret, std::nullopt, { 2 } });
        function.blocks.push_back(std::move(block));
        module.functions.push_back(std::move(function));
        joyeer::llvmbackend::EmitOptions options;
        options.optimizationLevel = joyeer::OptimizationLevel::O0;
        const auto result = joyeer::llvmbackend::Emitter().emit(module, options);
        ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
        EXPECT_NE(result.text.find(expected), std::string::npos) << result.text;
    }
}

// Opcode values are dense (decision 0028, stage 4): a wire payload naming a value past the table reaches the
// backend's own verifier, which rejects the module before any code is generated.
TEST(LLVMBackendABITest, RejectsAnOpcodeOutsideTheTable) {
    joyeer::ir::Module module;
    module.sourceName = "unknown-opcode.joyeer";
    module.types = { { 0, "Void", joyeer::typing::TypeKind::voidType } };
    joyeer::ir::Function function;
    function.id = 0;
    function.name = "run";
    function.resultType = 0;
    function.entry = 0;
    joyeer::ir::BasicBlock block { 0, "entry" };
    block.instructions.push_back(
            { static_cast<joyeer::ir::Opcode>(static_cast<int>(joyeer::ir::Opcode::stackBlock) + 1) });
    block.instructions.push_back({ joyeer::ir::Opcode::ret });
    function.blocks.push_back(std::move(block));
    module.functions.push_back(std::move(function));

    joyeer::llvmbackend::wire::Writer writer;
    writer(module);
    const JoyeerBackendModuleOptions options {
        JOYEER_BACKEND_ABI_VERSION, sizeof(JoyeerBackendModuleOptions), joyeer::llvmbackend::wire::version,
        writer.bytes.data(), writer.bytes.size(), JOYEER_BACKEND_O0, 0, 0, 0,
    };
    std::string messages;
    const auto collect = [](void* context, const JoyeerBackendIRDiagnostic* diagnostic) noexcept {
        static_cast<std::string*>(context)->append(diagnostic->message, diagnostic->messageSize).append("\n");
    };
    JoyeerBackendModule* nativeModule = nullptr;
    const auto status = joyeer_backend_build_module(&options, &nativeModule, collect, &messages);
    EXPECT_EQ(status, JOYEER_BACKEND_INVALID_IR);
    EXPECT_EQ(nativeModule, nullptr);
    if (nativeModule != nullptr) joyeer_backend_destroy_module(nativeModule);
    EXPECT_NE(messages.find("unknown opcode"), std::string::npos) << messages;
}

TEST_F(LLVMBackendTest, InternalizesNonExportedFunctionsForObjectOutput) {
    joyeer::llvmbackend::EmitOptions options;
    options.internalizeFunctions = true;
    ASSERT_NO_FATAL_FAILURE(emit(
            "func helper(x: Int): Int { return x + 1 }\n"
            "func main() { print(value: helper(x: 41)) }\n",
            false, options));
    ASSERT_TRUE(result.succeeded()) << joyeer::llvmbackend::dump(result.diagnostics);
    EXPECT_TRUE(result.hasEntryPoint);
    EXPECT_NE(result.text.find("define internal "), std::string::npos) << result.text;
    EXPECT_NE(result.text.find("define i64 @joyeer_main("), std::string::npos) << result.text;
    EXPECT_NE(result.text.find("define i32 @joyeer_main_uses_arguments("), std::string::npos) << result.text;
    // No joyeer_fn_* function may retain external linkage in object output.
    EXPECT_EQ(result.text.find("define i64 @joyeer_fn_"), std::string::npos) << result.text;
    EXPECT_EQ(result.text.find("define void @joyeer_fn_"), std::string::npos) << result.text;
}

TEST(LLVMBackendABITest, RejectsInvalidInternalizeFlag) {
    joyeer::ir::Module module;
    module.sourceName = "invalid-flag.joyeer";
    module.types = { { 0, "Void", joyeer::typing::TypeKind::voidType } };
    joyeer::llvmbackend::wire::Writer writer;
    writer(module);
    const JoyeerBackendModuleOptions options {
        JOYEER_BACKEND_ABI_VERSION, sizeof(JoyeerBackendModuleOptions), joyeer::llvmbackend::wire::version,
        writer.bytes.data(), writer.bytes.size(), JOYEER_BACKEND_O0, 0, 0, 0,
        nullptr, 2,
    };
    JoyeerBackendModule* nativeModule = nullptr;
    EXPECT_EQ(joyeer_backend_build_module(&options, &nativeModule, nullptr, nullptr),
              JOYEER_BACKEND_INVALID_ARGUMENT);
    EXPECT_EQ(nativeModule, nullptr);
}

TEST(LLVMBackendABITest, RejectsUnsupportedTargetTriples) {
    joyeer::ir::Module module;
    module.sourceName = "bad-target.joyeer";
    module.types = { { 0, "Void", joyeer::typing::TypeKind::voidType } };
    joyeer::llvmbackend::wire::Writer writer;
    writer(module);
    for (const char* triple : {
            "arm64-apple-tvos17.0",
            "arm64-apple-darwin",
            "arm64-apple-ios17.0-macabi",
            "arm64-apple-ios15.0",
            "x86_64-apple-ios17.0",
            "not-a-valid-triple",
        }) {
        const JoyeerBackendModuleOptions options {
            JOYEER_BACKEND_ABI_VERSION, sizeof(JoyeerBackendModuleOptions), joyeer::llvmbackend::wire::version,
            writer.bytes.data(), writer.bytes.size(), JOYEER_BACKEND_O0, 0, 0, 0,
            triple, 0,
        };
        JoyeerBackendModule* nativeModule = nullptr;
        EXPECT_EQ(joyeer_backend_build_module(&options, &nativeModule, nullptr, nullptr),
                  JOYEER_BACKEND_INVALID_IR) << triple;
        EXPECT_EQ(nativeModule, nullptr) << triple;
    }
}

#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
TEST_F(LLVMBackendTest, EmitsIosAndSimulatorArm64MachOObjectsWithBuildVersion) {
    struct Case {
        const char* triple;
        uint32_t expectedPlatform; // Mach-O PLATFORM_IOS = 2, PLATFORM_IOSSIMULATOR = 7
    };
    for (const auto& item : {
            Case {"arm64-apple-ios17.0", 2u},
            Case {"arm64-apple-ios17.0-simulator", 7u},
        }) {
        joyeer::llvmbackend::EmitOptions emitOptions;
        emitOptions.emitText = false;
        emitOptions.emitLineTables = true;
        emitOptions.emitVariables = true;
        emitOptions.debugInfoFormat = joyeer::DebugInfoFormat::dwarf;
        emitOptions.targetTriple = item.triple;
        emitOptions.internalizeFunctions = true;
        ASSERT_NO_FATAL_FAILURE(emit(
                "func add(a: Int, b: Int): Int { return a + b }\n"
                "func main() { print(value: add(a: 20, b: 22)) }\n",
                true, emitOptions));
        ASSERT_TRUE(result.succeeded()) << item.triple << ": " << joyeer::llvmbackend::dump(result.diagnostics);
        ASSERT_NE(result.module, nullptr);

        const auto outPath = std::filesystem::temp_directory_path() /
                ("joyeer-ios-test-" + std::to_string(getpid()) + "-" + std::to_string(item.expectedPlatform) + ".o");
        joyeer::native::LinkOptions linkOptions;
        linkOptions.outputFile = outPath;
        linkOptions.optimizationLevel = joyeer::OptimizationLevel::O2;
        linkOptions.debugInfo.emitLineTables = true;
        linkOptions.debugInfo.emitVariables = true;
        linkOptions.module = result.module;
        linkOptions.targetTriple = item.triple;
        const auto emitted = joyeer::native::Linker().emitObject("", linkOptions);
        ASSERT_TRUE(emitted.succeeded()) << item.triple << ": " << joyeer::native::dump(emitted.diagnostics);

        std::ifstream file(outPath, std::ios::binary);
        ASSERT_TRUE(file.good());
        const std::vector<uint8_t> bytes(
                (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        std::error_code ec;
        std::filesystem::remove(outPath, ec);

        auto readU32 = [&](size_t off) -> uint32_t {
            return static_cast<uint32_t>(bytes[off]) |
                    (static_cast<uint32_t>(bytes[off + 1]) << 8) |
                    (static_cast<uint32_t>(bytes[off + 2]) << 16) |
                    (static_cast<uint32_t>(bytes[off + 3]) << 24);
        };
        ASSERT_GE(bytes.size(), 32u);
        EXPECT_EQ(readU32(0), 0xfeedfacfu);   // MH_MAGIC_64
        EXPECT_EQ(readU32(4), 0x0100000cu);   // CPU_TYPE_ARM64
        const uint32_t ncmds = readU32(16);
        size_t cursor = 32;
        bool foundBuildVersion = false;
        bool foundDebugLine = false;
        for (uint32_t cmd = 0; cmd < ncmds && cursor + 8 <= bytes.size(); ++cmd) {
            const uint32_t cmdId = readU32(cursor);
            const uint32_t cmdSize = readU32(cursor + 4);
            if (cmdId == 0x32u && cursor + 24 <= bytes.size()) { // LC_BUILD_VERSION
                foundBuildVersion = true;
                EXPECT_EQ(readU32(cursor + 8), item.expectedPlatform) << item.triple;
                EXPECT_EQ(readU32(cursor + 12), 0x00110000u) << item.triple; // 17.0.0
            } else if (cmdId == 0x19u && cursor + 72 <= bytes.size()) { // LC_SEGMENT_64
                const uint32_t nsects = readU32(cursor + 64);
                size_t sect = cursor + 72;
                for (uint32_t s = 0; s < nsects && sect + 80 <= bytes.size(); ++s, sect += 80) {
                    const std::string_view sectName(reinterpret_cast<const char*>(&bytes[sect]), 12);
                    if (sectName == "__debug_line") foundDebugLine = true;
                }
            }
            cursor += cmdSize;
        }
        EXPECT_TRUE(foundBuildVersion) << item.triple;
        EXPECT_TRUE(foundDebugLine) << item.triple << " (DWARF __debug_line must survive -O2 inlining into joyeer_main)";
    }
}
#endif
} // namespace
