#include "preprocessor.h"

#include <clang/Basic/FileManager.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Frontend/FrontendActions.h>
#include <clang/Frontend/Utils.h>
#include <clang/Tooling/Tooling.h>
#include <cstring>
#include <llvm/Support/raw_ostream.h>

namespace bof3 {

namespace {

class CapturePreprocessedAction : public clang::PreprocessorFrontendAction {
public:
    explicit CapturePreprocessedAction(std::string& out) : out_(out) {}

protected:
    void ExecuteAction() override {
        clang::CompilerInstance& ci = getCompilerInstance();
        clang::PreprocessorOutputOptions opts = ci.getPreprocessorOutputOpts();
        opts.ShowCPP = 1;
        opts.ShowComments = 0;
        opts.ShowLineMarkers = 1;
        opts.ShowMacros = 0;
        llvm::raw_string_ostream os(out_);
        clang::DoPrintPreprocessedInput(ci.getPreprocessor(), &os, opts);
        os.flush();
    }

private:
    std::string& out_;
};

bool ParseLineDirectiveFile(std::string_view line, std::string& out_file) {
    // Matches: `# 123 "/path/to/file.h" ...` or `#line 123 "/path/to/file.h"`
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        ++i;
    }
    if (i >= line.size() || line[i] != '#') {
        return false;
    }
    ++i;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        ++i;
    }
    if (line.substr(i, 4) == "line") {
        i += 4;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
            ++i;
        }
    }
    if (i >= line.size() || line[i] < '0' || line[i] > '9') {
        return false;
    }
    size_t q1 = line.find('"', i);
    if (q1 == std::string_view::npos) {
        return false;
    }
    size_t q2 = line.find('"', q1 + 1);
    if (q2 == std::string_view::npos) {
        return false;
    }
    out_file = std::string(line.substr(q1 + 1, q2 - q1 - 1));
    return true;
}

void IndexSystemRanges(const std::string& code, std::vector<std::pair<size_t, size_t>>& ranges) {
    ranges.clear();
    std::string current_file;
    bool in_system = false;
    size_t range_start = 0;

    size_t pos = 0;
    while (pos < code.size()) {
        size_t nl = code.find('\n', pos);
        size_t line_end = (nl == std::string::npos) ? code.size() : nl + 1;
        std::string_view line(code.data() + pos, line_end - pos);

        std::string next_file;
        if (ParseLineDirectiveFile(line, next_file)) {
            bool next_sys = IsSystemOrRuntimeFile(next_file);
            if (!in_system && next_sys) {
                in_system = true;
                range_start = pos;
            } else if (in_system && !next_sys) {
                ranges.emplace_back(range_start, pos);
                in_system = false;
            }
            current_file = next_file;
        }
        pos = line_end;
    }
    if (in_system) {
        ranges.emplace_back(range_start, code.size());
    }
}

}  // namespace

bool IsSystemOrRuntimeFile(const std::string& filename) {
    if (filename.empty()) {
        return false;
    }
    if (filename.rfind("/usr/", 0) == 0 || filename.rfind("/lib/", 0) == 0) {
        return true;
    }
    if (filename.front() == '<') {
        // <built-in>, <command line>, <scratch space>
        return true;
    }
    auto ends_with = [&](std::string_view suffix) {
        return filename.size() >= suffix.size() &&
               filename.compare(filename.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    if (ends_with("bof3_lower_runtime.h") || ends_with("bof3_port.h")) {
        return true;
    }
    return false;
}

bool PreprocessForI686(const std::string& input_path,
                       const std::vector<std::string>& extra_clang_args,
                       const std::string& resource_dir, PreprocessedUnit& out, std::string& error) {
    std::vector<std::string> cmd;
    cmd.push_back("clang");
    cmd.push_back("-x");
    cmd.push_back("c");
    cmd.push_back("-target");
    cmd.push_back("i686-pc-linux-gnu");
    if (!resource_dir.empty()) {
        cmd.push_back("-resource-dir");
        cmd.push_back(resource_dir);
    }
    cmd.push_back("-std=gnu89");
    cmd.push_back("-funsigned-char");
    cmd.push_back("-w");
    cmd.push_back("-DBOF3_LOWER=1");
    for (const auto& arg : extra_clang_args) {
        cmd.push_back(arg);
    }
    cmd.push_back("-fsyntax-only");
    cmd.push_back(input_path);

    llvm::IntrusiveRefCntPtr<clang::FileManager> files(
        new clang::FileManager(clang::FileSystemOptions()));
    out.code.clear();
    clang::tooling::ToolInvocation invocation(
        cmd, std::make_unique<CapturePreprocessedAction>(out.code), files.get());
    if (!invocation.run()) {
        error = "i686 preprocessing failed for: " + input_path;
        return false;
    }

    IndexSystemRanges(out.code, out.system_ranges);
    return true;
}

}  // namespace bof3
