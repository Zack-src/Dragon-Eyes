#include "parser/clang_support.hpp"

#include <algorithm>

#include "util/files.hpp"

namespace dragon_eyes {

std::string take(CXString text) {
    const char* raw = clang_getCString(text);
    std::string result = raw != nullptr ? raw : "";
    clang_disposeString(text);
    return result;
}

std::string spelling(CXCursor cursor) {
    return take(clang_getCursorSpelling(cursor));
}
std::string usr(CXCursor cursor) {
    return take(clang_getCursorUSR(cursor));
}
std::string typeName(CXType type) {
    return take(clang_getTypeSpelling(type));
}

std::vector<CXCursor> childrenOf(CXCursor cursor) {
    std::vector<CXCursor> children;
    clang_visitChildren(
        cursor,
        [](CXCursor child, CXCursor, CXClientData data) {
            static_cast<std::vector<CXCursor>*>(data)->push_back(child);
            return CXChildVisit_Continue;
        },
        &children);
    return children;
}

CXCursor strip(CXCursor cursor) {
    while (cursor.kind == CXCursor_UnexposedExpr || cursor.kind == CXCursor_ParenExpr) {
        const auto children = childrenOf(cursor);
        if (children.size() != 1) break;
        cursor = children.front();
    }
    return cursor;
}

std::string qualifiedName(CXCursor cursor) {
    std::string result = spelling(cursor);
    for (CXCursor parent = clang_getCursorSemanticParent(cursor);
         clang_Cursor_isNull(parent) == 0 && clang_isTranslationUnit(parent.kind) == 0 &&
         clang_isInvalid(parent.kind) == 0;
         parent = clang_getCursorSemanticParent(parent)) {
        const std::string name = spelling(parent);
        const bool hidden = name.empty() || name.starts_with("__") || name.starts_with("(") ||
                            parent.kind == CXCursor_LinkageSpec;
        if (!hidden) result = name + "::" + result;
    }
    return result;
}

CXCursor templateOrSelf(CXCursor cursor) {
    const CXCursor generic = clang_getSpecializedCursorTemplate(cursor);
    return clang_Cursor_isNull(generic) != 0 ? cursor : generic;
}

bool isClassKind(CXCursorKind kind) {
    return kind == CXCursor_ClassDecl || kind == CXCursor_StructDecl ||
           kind == CXCursor_UnionDecl || kind == CXCursor_ClassTemplate ||
           kind == CXCursor_ClassTemplatePartialSpecialization;
}

bool isFunctionKind(CXCursorKind kind) {
    return kind == CXCursor_FunctionDecl || kind == CXCursor_CXXMethod ||
           kind == CXCursor_Constructor || kind == CXCursor_Destructor ||
           kind == CXCursor_ConversionFunction || kind == CXCursor_FunctionTemplate;
}

Position positionOf(CXSourceLocation location) {
    Position position;
    clang_getExpansionLocation(location, &position.file, &position.line, &position.column,
                               &position.offset);
    return position;
}

const std::string& TuContext::projectPath(CXFile file) {
    const auto [it, inserted] = paths_.try_emplace(file);
    if (!inserted || file == nullptr) return it->second;
    std::string name = take(clang_File_tryGetRealPathName(file));
    if (name.empty()) name = take(clang_getFileName(file));
    std::string relative = relativeTo(root_, normalized(fromUtf8(name)));
    if (!relative.empty() && !isExcluded(config_.exclude, relative)) {
        it->second = std::move(relative);
        visited_.insert(it->second);
    }
    return it->second;
}

bool TuContext::inProject(CXCursor cursor) {
    const Position position = positionOf(clang_getCursorLocation(cursor));
    return position.file != nullptr && !projectPath(position.file).empty();
}

Location TuContext::locate(CXSourceLocation location) {
    const Position position = positionOf(location);
    return {projectPath(position.file), position.line, position.column};
}

std::string_view SourceText::textBetween(CXFile file, unsigned start, unsigned end) const {
    if (file == nullptr || start >= end) return {};
    std::size_t size = 0;
    const char* contents = clang_getFileContents(unit_, file, &size);
    if (contents == nullptr || end > size) return {};
    return {contents + start, end - start};
}

std::string_view SourceText::text(CXCursor cursor) const {
    const CXSourceRange range = clang_getCursorExtent(cursor);
    const Position start = positionOf(clang_getRangeStart(range));
    const Position end = positionOf(clang_getRangeEnd(range));
    if (start.file != end.file) return {};
    return textBetween(start.file, start.offset, end.offset);
}

void MacroRanges::add(CXCursor expansion) {
    const CXSourceRange range = clang_getCursorExtent(expansion);
    const Position start = positionOf(clang_getRangeStart(range));
    const Position end = positionOf(clang_getRangeEnd(range));
    ranges_[start.file].emplace_back(start.offset, std::max(end.offset, start.offset + 1));
}

bool MacroRanges::covers(CXCursor cursor) const {
    const Position position = positionOf(clang_getCursorLocation(cursor));
    const auto ranges = ranges_.find(position.file);
    if (ranges == ranges_.end()) return false;
    return std::ranges::any_of(ranges->second, [&](const auto& range) {
        return position.offset >= range.first && position.offset < range.second;
    });
}

}  // namespace dragon_eyes
