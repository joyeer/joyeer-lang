#include "compiler+service.h"

#include "compiler/frontend/lexparser.h"
#include "compiler/frontend/nameresolution.h"
#include "compiler/frontend/parser.h"
#include "compiler/frontend/platform.h"
#include "compiler/frontend/typechecking.h"
#include "compiler/ir/irlowering.h"
#include "compiler/frontend/semanticanalysis.h"
#include "compiler/codegen/llvm.h"

#include <algorithm>
#include <cwctype>
#include <deque>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <sstream>
#include <unordered_set>
#include <utility>

#ifndef JOYEER_MACOS_DEPLOYMENT_TARGET
#define JOYEER_MACOS_DEPLOYMENT_TARGET ""
#endif

namespace {

std::filesystem::path normalizedPath(const std::filesystem::path& path) {
    std::error_code error;
    auto result = std::filesystem::weakly_canonical(path, error);
    if (!error) return result;
    error.clear();
    result = std::filesystem::absolute(path, error);
    return (error ? path : result).lexically_normal();
}

bool pathsAlias(const std::filesystem::path& left, const std::filesystem::path& right) {
    std::error_code error;
    if (std::filesystem::equivalent(left, right, error) && !error) return true;
#if defined(_WIN32)
    const auto key = [](const std::filesystem::path& path) {
        auto text = normalizedPath(path).native();
        std::replace(text.begin(), text.end(), L'/', L'\\');
        std::wstring result;
        size_t start = 0;
        while (start <= text.size()) {
            const auto end = text.find(L'\\', start);
            auto component = text.substr(start, end == std::wstring::npos ? text.size() - start : end - start);
            if (!component.empty() && component.back() != L':') {
                while (!component.empty() && (component.back() == L' ' || component.back() == L'.')) {
                    component.pop_back();
                }
            }
            std::transform(component.begin(), component.end(), component.begin(),
                    [](wchar_t value) { return static_cast<wchar_t>(std::towlower(value)); });
            if (start != 0) result.push_back(L'\\');
            result += component;
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
        return result;
    };
    return key(left) == key(right);
#else
    return normalizedPath(left) == normalizedPath(right);
#endif
}

std::string pathUtf8(const std::filesystem::path& path) {
    const auto encoded = path.generic_u8string();
    return std::string(
            reinterpret_cast<const char*>(encoded.data()),
            encoded.size());
}

joyeer::ir::SourceInfo sourceInfoFor(const SourceFile::Ptr& sourcefile) {
    std::error_code error;
    auto sourcePath = std::filesystem::absolute(
            sourcefile->getAbstractPath(),
            error);
    if (error) {
        sourcePath = sourcefile->getAbstractPath();
    }
    sourcePath = sourcePath.lexically_normal();
    return joyeer::ir::SourceInfo {
        pathUtf8(sourcePath.filename()),
        pathUtf8(sourcePath.parent_path()),
        static_cast<uint64_t>(sourcefile->content.size()),
        sourcefile->lineStarts,
    };
}

void reportSpannedDiagnostic(
    Diagnostics* diagnostics,
    const std::vector<SourceFile::Ptr>& sources,
    SourceSpan span,
    ErrorLevel level,
    std::string code,
    const std::string& message,
    std::optional<std::string> help = std::nullopt,
    std::optional<DiagnosticFixIt> fixIt = std::nullopt,
    std::vector<DiagnosticSourceNote> notes = {}) {
    const auto& sourcefile = sources.at(span.sourceId);
    diagnostics->reportSourceDiagnostic(
        level,
        std::move(code),
        sourcefile->getLocation(),
        sourcefile->content,
        sourcefile->lineStarts,
        span.offset,
        span.length,
        message,
        std::move(help),
        std::move(fixIt),
        std::move(notes));
}

} // namespace

#define CHECK_ERROR_RETURN \
    if(diagnostics->hasFailure()) { \
        return; \
    }

CompilerService::CompilerService(Diagnostics* diagnostics, joyeer::CompileOptions opts):
        options(std::move(opts)) {
    this->diagnostics = diagnostics;
}

void CompilerService::compile(const std::filesystem::path& inputFile) {
    sourceFiles.clear();
    compilationSources.clear();
    parsedSourceCount = 0;
    implicitLibraries.clear();
    lastCompiledSourceFile.reset();
    if (!options.targetTriple.empty()) {
        const auto parsed = joyeer::parseTargetTriple(options.targetTriple, JOYEER_MACOS_DEPLOYMENT_TARGET);
        if (!parsed.has_value() || parsed->platform != options.targetPlatform) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                    "unsupported or inconsistent target triple '" + options.targetTriple + "'");
            return;
        }
        options.targetTriple = parsed->normalizedTriple;
        if (options.outputMode == joyeer::OutputMode::executable && !joyeer::isHostTarget(*parsed)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                    "executable linking (-o) is supported only for the host target; use --emit-object for '" +
                    parsed->normalizedTriple + "'");
            return;
        }
        if (options.outputMode != joyeer::OutputMode::validate && !joyeer::supportsCodeGeneration(*parsed)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                    "code generation for target '" + parsed->normalizedTriple +
                    "' is not supported on this host");
            return;
        }
    } else if (options.targetPlatform != joyeer::semantic::hostPlatform() &&
        options.outputMode != joyeer::OutputMode::validate) {
        // Without an admitted cross-target triple, other platforms are validation-only.
        diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.unsupported-target-platform",
                std::string("target platform '") + joyeer::semantic::platformName(options.targetPlatform) +
                "' can only be used for validation on a " +
                joyeer::semantic::platformName(joyeer::semantic::hostPlatform()) + " host");
        return;
    }
    if ((!options.runtimeModules.empty() || options.outputMode == joyeer::OutputMode::runtimeObject) &&
        options.moduleName.empty()) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                "runtime compilation requires explicit named compilation units");
        return;
    }
    if (!options.moduleName.empty() || !options.sourceFiles.empty()) {
        if (!inputFile.empty()) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "module.conflicting-input",
                    "explicit compilation-unit sources and the single-file compile argument are mutually exclusive");
            return;
        }
        compileModules();
        return;
    }
    if (!options.modules.empty()) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "module.missing-root",
                "dependency source sets require a named root compilation unit");
        return;
    }
    auto sourcefile = findSourceFile(inputFile);
    lastCompiledSourceFile = sourcefile;
    if (!protectInputs({sourcefile->getAbstractPath()})) return;
    const bool authorized = std::find(options.runtimeModules.begin(), options.runtimeModules.end(),
            options.moduleName) != options.runtimeModules.end();
    auto root = parse(sourcefile, authorized);
    if (root == nullptr) return;
    if (options.standardLibrary && !root->imports.empty()) {
        // A single file may import the toolchain's standard modules.
        joyeer::StandardLibrary standard(options.libraryDirectory);
        std::string problem;
        const auto status = standard.load(problem);
        if (status == joyeer::StandardLibrary::Status::invalid) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "toolchain.library-mismatch",
                    "standard library under '" + pathUtf8(options.libraryDirectory) + "' cannot be used: " + problem);
            return;
        }
        if (status == joyeer::StandardLibrary::Status::ready &&
            std::any_of(root->imports.begin(), root->imports.end(),
                        [&](const auto& import) { return standard.contains(import.name); })) {
            compileModules(inputFile);
            return;
        }
    }
    for (const auto& import : root->imports) {
        reportSpannedDiagnostic(diagnostics, compilationSources, import.span, ErrorLevel::failure,
                "module.unknown-import", "unknown module '" + import.name + "'; use --module-name and --module-source");
    }
    CHECK_ERROR_RETURN
    compile({joyeer::semantic::ModuleInput {"", {root}}});
}

bool CompilerService::protectInputs(const std::vector<std::filesystem::path>& inputs) {
    if (options.outputMode == joyeer::OutputMode::validate) return true;
#if defined(_WIN32)
    if (options.outputFile.filename().native().find(L':') != std::wstring::npos) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.output-file-error",
                "output paths must not use Windows alternate data streams");
        return false;
    }
#endif
    auto pdb = options.outputFile;
    pdb.replace_extension(".pdb");
    auto protectedInputs = inputs;
    protectedInputs.insert(protectedInputs.end(), options.nativeLibraries.begin(), options.nativeLibraries.end());
    for (const auto& input : protectedInputs) {
        if (pathsAlias(input, options.outputFile)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.output-file-error",
                "output path must not overwrite input file '" + pathUtf8(input) + "'");
            return false;
        }
#if defined(_WIN32)
        if (options.outputMode == joyeer::OutputMode::executable && pathsAlias(input, pdb)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.output-file-error",
                "sibling PDB cleanup path must not overwrite input file '" + pathUtf8(input) + "'");
            return false;
        }
#endif
    }
    return true;
}

void CompilerService::compileModules(const std::filesystem::path& singleFile) {
    struct Module {
        std::string name;
        std::vector<std::filesystem::path> files;
        joyeer::semantic::ModuleInput syntax;
        enum State { unseen, visiting, done } state = unseen;
    };
    std::deque<Module> graph; // stable references while standard modules are appended
    std::vector<std::filesystem::path> allInputs;
    std::unordered_map<std::string, size_t> names;
    // A single-file compile is an unnamed root whose imports resolve to standard modules.
    std::vector<joyeer::ModuleSources> sourceSets;
    if (singleFile.empty()) {
        sourceSets = options.modules;
        sourceSets.insert(sourceSets.begin(), {options.moduleName, options.sourceFiles});
    } else {
        sourceSets.push_back({"", {singleFile}});
    }
    std::optional<joyeer::StandardLibrary> standard;
    std::string standardProblem;
    bool standardInvalid = false;
    if (options.standardLibrary) {
        joyeer::StandardLibrary library(options.libraryDirectory);
        const auto status = library.load(standardProblem);
        if (status == joyeer::StandardLibrary::Status::ready) {
            standard = std::move(library);
        } else if (status == joyeer::StandardLibrary::Status::invalid) {
            standardInvalid = true;
        }
    }
    std::unordered_set<std::string> runtimeModules;
    for (const auto& name : options.runtimeModules) {
        if (!runtimeModules.insert(name).second ||
            std::none_of(sourceSets.begin(), sourceSets.end(),
                         [&](const auto& sourceSet) { return sourceSet.name == name; })) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                    "runtime context must select a unique, explicitly supplied module: '" + name + "'");
            return;
        }
    }
    std::unordered_set<std::string> coreModules;
    for (const auto& name : options.coreModules) {
        if (!coreModules.insert(name).second || !runtimeModules.contains(name)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                    "a core unit must be a unique runtime module: '" + name + "'");
            return;
        }
    }
    if (options.outputMode == joyeer::OutputMode::runtimeObject &&
        !runtimeModules.contains(options.moduleName)) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-runtime-context",
                "runtime-object output requires an explicitly authorized root module");
        return;
    }
    for (const auto& sourceSet : sourceSets) {
        if (!(!singleFile.empty() && sourceSet.name.empty()) && !joyeer::isModuleName(sourceSet.name)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "module.invalid-name",
                    "invalid logical module name '" + sourceSet.name + "'");
            return;
        }
        if (names.contains(sourceSet.name)) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "module.duplicate-name",
                    "duplicate module source set '" + sourceSet.name + "'");
            return;
        }
        if (sourceSet.files.empty()) {
            diagnostics->reportDiagnostic(ErrorLevel::failure, "module.empty",
                    "module '" + sourceSet.name + "' has no source files");
            return;
        }
        Module module {sourceSet.name, {}, {sourceSet.name, {}}};
        // Authorization belongs to each supplied unit, never to its imports.
        module.syntax.runtimeContext = runtimeModules.contains(sourceSet.name);
        module.syntax.coreContext = coreModules.contains(sourceSet.name);
        for (const auto& input : sourceSet.files) {
            if (input.empty()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "module.read-source",
                        "module '" + sourceSet.name + "' contains an empty source path");
                return;
            }
            std::error_code error;
            const auto path = input.is_relative() ? options.workingDirectory / input : input;
            const auto file = std::filesystem::canonical(path, error);
            if (error) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "module.read-source",
                        "cannot resolve source file '" + pathUtf8(path) +
                        "' for module '" + sourceSet.name + "': " + error.message());
                return;
            }
            const bool regular = std::filesystem::is_regular_file(file, error);
            if (error || !regular) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "module.read-source",
                        "module '" + sourceSet.name + "' requires a regular source file: '" +
                    pathUtf8(path) + "'" + (error ? ": " + error.message() : ""));
                return;
            }
            if (std::any_of(allInputs.begin(), allInputs.end(),
                    [&](const auto& earlier) { return pathsAlias(earlier, file); })) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "module.duplicate-source",
                    "source file is supplied more than once: '" + pathUtf8(file) + "'");
                return;
            }
            allInputs.push_back(file);
            module.files.push_back(file);
        }
        std::sort(module.files.begin(), module.files.end());
        names.emplace(sourceSet.name, graph.size());
        graph.push_back(std::move(module));
    }
    if (!protectInputs(allInputs)) return;

    // Resolve an import that no supplied source set provides against the toolchain.
    const auto addStandard = [&](const auto& import) -> bool {
        if (standardInvalid) {
            reportSpannedDiagnostic(diagnostics, compilationSources, import.span, ErrorLevel::failure,
                    "toolchain.library-mismatch",
                    "standard library under '" + pathUtf8(options.libraryDirectory) + "' cannot be used: " + standardProblem);
            return false;
        }
        if (!standard || !standard->contains(import.name)) {
            reportSpannedDiagnostic(diagnostics, compilationSources, import.span, ErrorLevel::failure,
                    "module.unknown-import", "unknown module '" + import.name + "'; provide --module-source name=file inputs");
            return false;
        }
        joyeer::StandardModule found;
        std::string problem;
        if (!standard->resolve(import.name, found, problem)) {
            reportSpannedDiagnostic(diagnostics, compilationSources, import.span, ErrorLevel::failure,
                    "toolchain.library-invalid", problem);
            return false;
        }
        Module module {found.name, {}, {found.name, {}}};
        // The toolchain, not the importer, authorizes a standard module's native bindings.
        module.syntax.runtimeContext = found.nativeBindings;
        for (const auto& source : found.sources) {
            std::error_code error;
            const auto file = std::filesystem::canonical(source, error);
            if (error || !std::filesystem::is_regular_file(file, error) || error) {
                reportSpannedDiagnostic(diagnostics, compilationSources, import.span, ErrorLevel::failure,
                        "toolchain.library-invalid",
                        "standard module '" + found.name + "' source is missing: '" + pathUtf8(source) + "'");
                return false;
            }
            module.files.push_back(file);
        }
        std::sort(module.files.begin(), module.files.end());
        for (const auto& library : found.nativeLibraries) {
            std::error_code error;
            if (!std::filesystem::is_regular_file(library, error) || error) {
                reportSpannedDiagnostic(diagnostics, compilationSources, import.span, ErrorLevel::failure,
                        "toolchain.library-invalid",
                        "standard module '" + found.name + "' native library is missing: '" + pathUtf8(library) + "'");
                return false;
            }
            const auto canonicalLibrary = std::filesystem::canonical(library, error);
            if (std::find(implicitLibraries.begin(), implicitLibraries.end(), canonicalLibrary) ==
                implicitLibraries.end()) {
                implicitLibraries.push_back(canonicalLibrary);
            }
        }
        names.emplace(found.name, graph.size());
        graph.push_back(std::move(module));
        return true;
    };

    std::vector<size_t> stack;
    std::vector<joyeer::semantic::ModuleInput> inputs;
    std::function<bool(size_t)> visit = [&](size_t index) {
        auto& module = graph[index];
        if (module.state == Module::done) return true;
        module.state = Module::visiting;
        stack.push_back(index);
        for (const auto& path : module.files) {
            auto file = findSourceFile(path);
            if (lastCompiledSourceFile == nullptr) lastCompiledSourceFile = file;
            auto syntax = parse(file, module.syntax.runtimeContext);
            if (syntax == nullptr) return false;
            module.syntax.files.push_back(std::move(syntax));
        }
        // Keep the root first while still discovering only reachable dependencies.
        inputs.push_back(module.syntax);
        for (const auto& file : module.syntax.files) {
            for (const auto& import : file->imports) {
                auto found = names.find(import.name);
                if (found == names.end()) {
                    if (!addStandard(import)) return false;
                    found = names.find(import.name);
                }
                if (graph[found->second].state == Module::visiting) {
                    std::ostringstream cycle;
                    const auto begin = std::find(stack.begin(), stack.end(), found->second);
                    for (auto item = begin; item != stack.end(); ++item) {
                        cycle << (graph[*item].name.empty() ? "<root>" : graph[*item].name) << " -> ";
                    }
                    cycle << import.name;
                    reportSpannedDiagnostic(diagnostics, compilationSources, import.span, ErrorLevel::failure,
                            "module.import-cycle", "module dependency cycle: " + cycle.str());
                    return false;
                }
                if (!visit(found->second)) return false;
            }
        }
        stack.pop_back();
        module.state = Module::done;
        return true;
    };
    if (visit(0)) compile(inputs);
}

SourceFile::Ptr CompilerService::findSourceFile(
        const std::filesystem::path& path,
        const std::filesystem::path& relativeFolder) {
    auto sourcefile = path;
    if(sourcefile.is_relative()) {
        // check the relative folder
        auto target = std::filesystem::path(relativeFolder) / path;
        if(std::filesystem::exists(target)) {
            sourcefile = target;
        }
    }

    const auto sourcefilePath = normalizedPath(sourcefile);
    if(sourceFiles.find(sourcefilePath) == sourceFiles.end()) {
        auto sf = std::make_shared<SourceFile>(options.workingDirectory, sourcefilePath);
        sourceFiles.insert({sourcefilePath, sf});
    }

    return sourceFiles.find(sourcefilePath)->second;
}


joyeer::syntax::SourceFileSyntax::Ptr CompilerService::parse(const SourceFile::Ptr& sourcefile, bool authorized) {
    if (!sourcefile->loaded()) {
        const auto tooLarge = sourcefile->loadingError() == SourceFile::LoadError::sourceTooLarge;
        diagnostics->reportDiagnostic(
                ErrorLevel::failure,
                tooLarge ? "lexer.source-too-large" : "source-file.read-failed",
                tooLarge
                        ? Diagnostics::errorSourceTooLarge
                        : "cannot read source file '" + sourcefile->getLocation() + "'");
        return nullptr;
    }

    LexParser lexParser(diagnostics);
    lexParser.parse(sourcefile);
    if (diagnostics->hasFailure()) return nullptr;
    if (compilationSources.size() > std::numeric_limits<uint32_t>::max()) {
        diagnostics->reportDiagnostic(ErrorLevel::failure, "module.too-many-sources",
                "module graph exceeds the source-file identity limit");
        return nullptr;
    }
    const auto sourceId = static_cast<uint32_t>(compilationSources.size());
    compilationSources.push_back(sourcefile);
    ++parsedSourceCount;
    for (auto& token : sourcefile->tokens) token->span.sourceId = sourceId;

    sourcefile->semanticModel.reset();
    sourcefile->typeCheckedModel.reset();
    sourcefile->joyeerIR.reset();
    sourcefile->llvmIR.clear();
    sourcefile->llvmHasEntryPoint = false;
    joyeer::parser::Parser parser(sourcefile->tokens, authorized);
    auto result = parser.parse();
    for(const auto& diagnostic : result.diagnostics) {
        reportSpannedDiagnostic(
                diagnostics,
                compilationSources,
                diagnostic.span,
                ErrorLevel::failure,
                joyeer::parser::diagnosticName(diagnostic.id),
                diagnostic.message,
                diagnostic.help,
                diagnostic.fixIt);
    }
    if (!result.succeeded()) {
        return nullptr;
    }
    return result.root;
}

void CompilerService::compile(const std::vector<joyeer::semantic::ModuleInput>& modules) {
    const auto& sourcefile = lastCompiledSourceFile;
    const auto selection = joyeer::semantic::selectPlatformDeclarations(modules, options.targetPlatform);
    for (const auto& diagnostic : selection) {
        auto message = diagnostic.message;
        std::vector<DiagnosticSourceNote> notes;
        if (diagnostic.related.has_value()) {
            if (diagnostic.related->sourceId == diagnostic.span.sourceId) {
                notes.push_back({diagnostic.related->offset, diagnostic.related->length,
                                 diagnostic.relatedMessage});
            } else {
                // Notes share their diagnostic's file, so name the other one.
                message += " (" + diagnostic.relatedMessage + " in '" +
                        compilationSources.at(diagnostic.related->sourceId)->getLocation() + "')";
            }
        }
        reportSpannedDiagnostic(
                diagnostics,
                compilationSources,
                diagnostic.span,
                ErrorLevel::failure,
                joyeer::semantic::diagnosticName(diagnostic.id),
                message,
                diagnostic.help.empty() ? std::nullopt : std::optional<std::string>(diagnostic.help),
                std::nullopt,
                std::move(notes));
    }
    if (!selection.empty()) {
        return;
    }

    const auto resolution = joyeer::semantic::NameResolver().resolve(modules);
    sourcefile->semanticModel = resolution.model;
    if (resolution.model != nullptr) {
        // Prelude sources follow the user sources in identity order; a span indexes this table.
        // A span's source ID indexes this table (decision 0024): the resolver numbers the prelude
        // sources densely after the highest user source, so each must land at its own ID. A prelude that
        // failed to parse already has its own diagnostic and keeps unnumbered tokens.
        const bool preludeFailed = std::any_of(resolution.diagnostics.begin(), resolution.diagnostics.end(),
                [](const auto& diagnostic) {
                    return diagnostic.id == joyeer::semantic::NameResolutionDiagnosticId::invalidPrelude;
                });
        for (const auto& prelude : resolution.model->preludeSources()) {
            if (prelude == nullptr) continue;
            if (!preludeFailed && !prelude->tokens.empty() &&
                prelude->tokens.front()->span.sourceId != compilationSources.size()) {
                diagnostics->reportDiagnostic(ErrorLevel::failure, "driver.invalid-source-table",
                        "the compiler prelude's source identity does not match the source table");
                return;
            }
            compilationSources.push_back(prelude);
        }
    }
    for (const auto& diagnostic : resolution.diagnostics) {
        reportSpannedDiagnostic(
                diagnostics,
                compilationSources,
                diagnostic.span,
                ErrorLevel::failure,
                joyeer::semantic::diagnosticName(diagnostic.id),
                diagnostic.message);
    }
    if (!resolution.succeeded()) {
        return;
    }

    const auto checking = joyeer::typing::TypeChecker().check(resolution.model);
    sourcefile->typeCheckedModel = checking.model;
    for (const auto& diagnostic : checking.diagnostics) {
        reportSpannedDiagnostic(
                diagnostics,
                compilationSources,
                diagnostic.span,
                ErrorLevel::failure,
                joyeer::typing::diagnosticName(diagnostic.id),
                    diagnostic.message,
                    diagnostic.help,
                diagnostic.fixIt,
                diagnostic.notes);
    }
    if (!checking.succeeded()) {
        return;
    }

    const auto analysis = joyeer::analysis::Analyzer().analyze(checking.model);
    for (const auto& diagnostic : analysis.diagnostics) {
        reportSpannedDiagnostic(
                diagnostics,
                compilationSources,
                diagnostic.span,
                diagnostic.severity == joyeer::analysis::Severity::warning
                    ? ErrorLevel::report
                    : ErrorLevel::failure,
                joyeer::analysis::diagnosticName(diagnostic.id),
                diagnostic.message,
                diagnostic.help,
                std::nullopt,
                diagnostic.notes);
    }
    if (!analysis.succeeded()) {
        return;
    }

    std::vector<joyeer::ir::SourceInfo> sources;
    for (const auto& source : compilationSources) sources.push_back(sourceInfoFor(source));
    const auto lowering = joyeer::lowering::Lowerer().lower(
            checking.model,
            sourcefile->getLocation(),
            sourceInfoFor(sourcefile),
            std::move(sources));
    sourcefile->joyeerIR = lowering.module;
    for (const auto& diagnostic : lowering.diagnostics) {
        reportSpannedDiagnostic(
                diagnostics,
                compilationSources,
                diagnostic.span,
                ErrorLevel::failure,
                joyeer::lowering::diagnosticName(diagnostic.id),
                diagnostic.message);
    }
    if (!lowering.succeeded()) {
        return;
    }
    lowering.module->isRuntimeObject = options.outputMode == joyeer::OutputMode::runtimeObject;

    const auto llvm = joyeer::llvmbackend::Emitter().emit(
            *lowering.module,
            joyeer::llvmbackend::EmitOptions {
                options.debugInfo.emitLineTables,
                options.debugInfo.format,
                options.optimizationLevel,
                options.debugInfo.emitVariables,
                options.outputMode == joyeer::OutputMode::llvmIR ||
                        options.outputMode == joyeer::OutputMode::validate,
                options.targetTriple,
                options.outputMode == joyeer::OutputMode::object,
            });
    sourcefile->llvmIR = llvm.text;
    sourcefile->llvmHasEntryPoint = llvm.hasEntryPoint;
    for (const auto& function : lowering.module->functions) {
        for (const auto& block : function.blocks) {
            for (const auto& instruction : block.instructions) {
                if (instruction.opcode != joyeer::ir::Opcode::call || !instruction.callee.has_value()) continue;
                const auto& callee = lowering.module->functions.at(*instruction.callee);
                if (callee.nativeBinding.has_value() &&
                    (callee.nativeBinding->symbol.starts_with("joyeer_thread_") ||
                     callee.nativeBinding->symbol.starts_with("joyeer_channel_"))) {
                    sourcefile->llvmUsesThreads = true;
                }
            }
        }
    }
    sourcefile->llvmModule = llvm.module;
    for (const auto& diagnostic : llvm.diagnostics) {
        reportSpannedDiagnostic(
                diagnostics,
                compilationSources,
                diagnostic.span,
                ErrorLevel::failure,
                joyeer::llvmbackend::diagnosticName(diagnostic.id),
                diagnostic.message);
    }
    if (!llvm.succeeded()) {
        return;
    }
    if (options.outputMode == joyeer::OutputMode::llvmIR) {
        std::ofstream output(options.outputFile, std::ios::binary);
        output << llvm.text;
        if (!output.good()) {
            diagnostics->reportDiagnostic(
                        ErrorLevel::failure,
                        "driver.output-file-error",
                        "cannot write LLVM IR output: " +
                        pathUtf8(options.outputFile));
        }
    }
}
