#ifndef __joyeer_compiler_compiler_service_h__
#define __joyeer_compiler_compiler_service_h__

#include "options.h"
#include "toolchain.h"
#include "compiler/frontend/sourcefile.h"
#include "compiler/frontend/syntax.h"
#include "compiler/frontend/nameresolution.h"
#include "compiler/diagnostics/diagnostic.h"

#include <filesystem>
#include <span>
#include <unordered_map>

class CompilerService {
public:
    explicit CompilerService(Diagnostics* diagnostics, joyeer::CompileOptions options);

    void compile(const std::filesystem::path& inputFile = {});

    [[nodiscard]] const SourceFile::Ptr& getLastCompiledSourceFile() const {
        return lastCompiledSourceFile;
    }

    // Native archives of standard modules that the compilation actually imported.
    [[nodiscard]] const std::vector<std::filesystem::path>& implicitNativeLibraries() const {
        return implicitLibraries;
    }

    [[nodiscard]] std::span<const SourceFile::Ptr> parsedSources() const {
        return std::span(compilationSources).first(parsedSourceCount);
    }

private:
    joyeer::syntax::SourceFileSyntax::Ptr parse(const SourceFile::Ptr& sourcefile, bool authorized = false);
    void compileModules(const std::filesystem::path& singleFile = {});
    void compile(const std::vector<joyeer::semantic::ModuleInput>& modules);
    bool protectInputs(const std::vector<std::filesystem::path>& inputs);

    SourceFile::Ptr findSourceFile(
            const std::filesystem::path& path,
            const std::filesystem::path& relativeFolder = {});

    joyeer::CompileOptions options;
    std::unordered_map<std::filesystem::path, SourceFile::Ptr> sourceFiles;
    SourceFile::Ptr lastCompiledSourceFile;
    std::vector<std::filesystem::path> implicitLibraries;
    std::vector<SourceFile::Ptr> compilationSources;
    size_t parsedSourceCount = 0;

    Diagnostics* diagnostics;
};
#endif
