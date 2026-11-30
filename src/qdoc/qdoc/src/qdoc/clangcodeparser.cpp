// Copyright (C) 2021 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0

#include "clangcodeparser.h"
#include "cppcodeparser.h"

#include "access.h"
#include "classnode.h"
#include "config.h"
#include "doc.h"
#include "enumnode.h"
#include "fnlookupresult.h"
#include "functionnode.h"
#include "genustypes.h"
#include "hiddenfriendtypekey.h"
#include "inclusionpolicy.h"
#include "namespacenode.h"
#include "propertynode.h"
#include "qdocdatabase.h"
#include "typedefnode.h"
#include "variablenode.h"
#include "sourcefileparser.h"
#include "utilities.h"

#include <QtCore/qdebug.h>
#include <QtCore/qdir.h>
#include <QtCore/qelapsedtimer.h>
#include <QtCore/qfile.h>
#include <QtCore/qregularexpression.h>
#include <QtCore/qscopedvaluerollback.h>
#include <QtCore/qtemporarydir.h>
#include <QtCore/qtextstream.h>
#include <QtCore/qvarlengtharray.h>

#include <clang-c/Index.h>

#include <clang/AST/ASTConcept.h>
#include <clang/AST/Decl.h>
#include <clang/AST/DeclFriend.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/Expr.h>
#include <clang/AST/ExprConcepts.h>
#include <clang/AST/Type.h>
#include <clang/AST/TypeLoc.h>
#include <clang/Basic/SourceLocation.h>
#include <clang/Frontend/ASTUnit.h>
#include <clang/Lex/Lexer.h>
#include <llvm/Support/Casting.h>

#include "clang/AST/QualTypeNames.h"
#include "template_declaration.h"

#include <algorithm>
#include <cstdio>
#include <optional>
#include <string_view>

QT_BEGIN_NAMESPACE

using namespace Qt::Literals::StringLiterals;

struct CompilationIndex {
    CXIndex index = nullptr;

    operator CXIndex() {
        return index;
    }

    ~CompilationIndex() {
        clang_disposeIndex(index);
    }
};

struct TranslationUnit {
    CXTranslationUnit tu = nullptr;

    operator CXTranslationUnit() {
        return tu;
    }

    operator bool() {
        return tu;
    }

    ~TranslationUnit() {
        clang_disposeTranslationUnit(tu);
    }
};

// We're printing diagnostics in ClangCodeParser::printDiagnostics,
// so avoid clang itself printing them.
static const auto kClangDontDisplayDiagnostics = 0;

static CXTranslationUnit_Flags flags_ = static_cast<CXTranslationUnit_Flags>(0);

constexpr const char fnDummyFileName[] = "/fn_dummyfile.cpp";

#ifndef QT_NO_DEBUG_STREAM
template<class T>
static QDebug operator<<(QDebug debug, const std::vector<T> &v)
{
    QDebugStateSaver saver(debug);
    debug.noquote();
    debug.nospace();
    const size_t size = v.size();
    debug << "std::vector<>[" << size << "](";
    for (size_t i = 0; i < size; ++i) {
        if (i)
            debug << ", ";
        debug << v[i];
    }
    debug << ')';
    return debug;
}
#endif // !QT_NO_DEBUG_STREAM

static void printDiagnostics(const CXTranslationUnit &translationUnit)
{
    if (!lcQdocClang().isDebugEnabled())
        return;

    static const auto displayOptions = CXDiagnosticDisplayOptions::CXDiagnostic_DisplaySourceLocation
                                     | CXDiagnosticDisplayOptions::CXDiagnostic_DisplayColumn
                                     | CXDiagnosticDisplayOptions::CXDiagnostic_DisplayOption;

    for (unsigned i = 0, numDiagnostics = clang_getNumDiagnostics(translationUnit); i < numDiagnostics; ++i) {
        auto diagnostic = clang_getDiagnostic(translationUnit, i);
        auto formattedDiagnostic = clang_formatDiagnostic(diagnostic, displayOptions);
        qCDebug(lcQdocClang) << clang_getCString(formattedDiagnostic);
        clang_disposeString(formattedDiagnostic);
        clang_disposeDiagnostic(diagnostic);
    }
}

/*!
 * Returns the underlying Decl that \a cursor represents.
 *
 * This can be used to drop back down from a LibClang's CXCursor to
 * the underlying C++ AST that Clang provides.
 *
 * It should be used when LibClang does not expose certain
 * functionalities that are available in the C++ AST.
 *
 * The CXCursor should represent a declaration. Usages of this
 * function on CXCursors that do not represent a declaration may
 * produce undefined results.
 */
static const clang::Decl* get_cursor_declaration(CXCursor cursor) {
    assert(clang_isDeclaration(clang_getCursorKind(cursor)));

    return static_cast<const clang::Decl*>(cursor.data[0]);
}


/*!
 * Returns a string representing the name of \a type as if it was
 * referred to at the end of the translation unit that it was parsed
 * from.
 *
 * For example, given the following code:
 *
 * \code
 * namespace foo {
 *    template<typename T>
 *    struct Bar {
 *       using Baz = const T&;
 *
 *       void bam(Baz);
 *    };
 * }
 * \endcode
 *
 * Given a parsed translation unit and an AST node, say \e {decl},
 * representing the parameter declaration of the first argument of \c {bam},
 * calling \c{get_fully_qualified_name(decl->getType(), * decl->getASTContext())}
 * would result in the string \c {foo::Bar<T>::Baz}.
 *
 * This should generally be used every time the stringified
 * representation of a type is acquired as part of parsing with Clang,
 * so as to ensure a consistent behavior and output.
 */
/*
 * Ensures that bare "(unnamed)" or "(anonymous)" markers in \a typeName
 * include the record keyword (struct, union, class). Without
 * anonymous tag locations, some LLVM versions omit the keyword
 * for some or all anonymous scopes. This function recovers the correct
 * keyword for each scope from the RecordDecl hierarchy.
 *
 * Only anonymous record types produce scope components in fully qualified
 * names — anonymous enums don't create "(unnamed enum)::" segments
 * because their enumerators are injected into the enclosing scope.
 *
 * For nested anonymous records such as "(unnamed)::(unnamed)" where the
 * outer scope is a union and the inner is a struct, each marker receives
 * its own keyword. The parent walk follows only RecordDecl contexts,
 * which is sufficient because only anonymous records produce these
 * scope components in Clang's fully qualified name output.
 *
 * The function assumes Clang produces structurally well-formed anonymous
 * markers: either bare "(unnamed)" or with a keyword "(unnamed struct)".
 * Malformed spellings would silently consume a keyword entry.
 */
static std::string ensureAnonymousTagKeyword(std::string typeName, clang::QualType type)
{
    const clang::RecordType *rt = type->getAs<clang::RecordType>();
    if (!rt)
        return typeName;

    // Collect keywords from innermost to outermost anonymous scope.
    std::vector<std::string> keywords;
    const clang::RecordDecl *decl = rt->getDecl();
    while (decl) {
        if (decl->getDeclName().isEmpty())
            keywords.emplace_back(decl->getKindName());
        const auto *parent = llvm::dyn_cast<clang::RecordDecl>(decl->getDeclContext());
        decl = parent;
    }
    // Reverse so index 0 is the outermost anonymous scope,
    // matching left-to-right marker order in the type string.
    std::reverse(keywords.begin(), keywords.end());

    // Scan left-to-right for "(unnamed" / "(anonymous" prefixes.
    // Each prefix corresponds to one anonymous scope in the keyword list.
    // Some LLVM versions already include the keyword (e.g., "(unnamed union)")
    // while others produce bare "(unnamed)". Only inject when missing.
    static constexpr std::string_view prefixes[] = { "(unnamed", "(anonymous" };
    size_t keywordIndex = 0;
    size_t pos = 0;
    while (pos < typeName.size() && keywordIndex < keywords.size()) {
        std::string_view foundPrefix;
        size_t foundPos = std::string::npos;
        for (auto prefix : prefixes) {
            size_t p = typeName.find(prefix, pos);
            if (p < foundPos) {
                foundPos = p;
                foundPrefix = prefix;
            }
        }
        if (foundPos == std::string::npos)
            break;

        size_t afterPrefix = foundPos + foundPrefix.size();
        if (afterPrefix < typeName.size() && typeName[afterPrefix] == ')') {
            // Bare marker — inject the keyword before ')'.
            typeName.insert(afterPrefix, " " + keywords[keywordIndex]);
            pos = afterPrefix + 1 + keywords[keywordIndex].size() + 1;
        } else {
            // Already has a keyword — skip past the closing ')'.
            size_t closePos = typeName.find(')', afterPrefix);
            pos = (closePos != std::string::npos) ? closePos + 1 : afterPrefix;
        }
        ++keywordIndex;
    }
    return typeName;
}

static std::string get_fully_qualified_type_name(clang::QualType type, const clang::ASTContext& declaration_context) {
    auto policy = declaration_context.getPrintingPolicy();
#if LIBCLANG_VERSION_MAJOR >= 23
    policy.AnonymousTagNameStyle = llvm::to_underlying(clang::PrintingPolicy::AnonymousTagMode::Plain);
#else
    policy.AnonymousTagLocations = false;
#endif
    std::string result = clang::TypeName::getFullyQualifiedName(type, declaration_context, policy);
    return ensureAnonymousTagKeyword(std::move(result), type);
}

/*
 * Normalizes anonymous type names in strings that do not come through
 * get_fully_qualified_type_name(), such as cursor spelling results.
 * Strips file-path locations from anonymous type names, transforming
 * patterns such as "(unnamed struct at /path/file.h:67)" into
 * "(unnamed struct)". The single-word token between the marker and
 * " at " is preserved as-is — this is intentionally broader than
 * just C++ record keywords so that any Clang spelling passes through
 * without an exhaustive keyword list.
 */
static QString cleanAnonymousTypeName(const QString &typeName) {
    if (!typeName.contains("(unnamed "_L1) && !typeName.contains("(anonymous "_L1))
        return typeName;

    static const QRegularExpression pattern(
        R"(\((unnamed|anonymous)(\s+\w+)\s+at\s+[^)]+\))"
    );
    QString cleaned = typeName;
    cleaned.replace(pattern, "(\\1\\2)"_L1);
    return cleaned;
}

/*
 * Retrieves expression as written in the original source code.
 *
 * declaration_context should be the ASTContext of the declaration
 * from which the expression was extracted from.
 *
 * If the expression contains a leading equal sign it will be removed.
 *
 * Leading and trailing spaces will be similarly removed from the expression.
 */
static std::string get_expression_as_string(const clang::Expr* expression, const clang::ASTContext& declaration_context) {
    QString default_value = QString::fromStdString(clang::Lexer::getSourceText(
        clang::CharSourceRange::getTokenRange(expression->getSourceRange()),
        declaration_context.getSourceManager(),
        declaration_context.getLangOpts()
    ).str());

    if (default_value.startsWith("="))
        default_value.remove(0, 1);

    default_value = default_value.trimmed();

    return default_value.toStdString();
}

/*
 * Recursively walks a constraint expression and collects the fully-qualified
 * name of every concept referenced by a ConceptSpecializationExpr in the
 * subtree.
 *
 * The walker shares the AST traversal context that the existing requires-clause
 * extraction already runs through, so the cost is one extra recursive descent
 * per constrained item — no second visitor and no second translation-unit pass.
 */
static void collect_concept_references(const clang::Stmt *node,
                                       std::vector<std::string> &out)
{
    if (!node)
        return;
    if (const auto *cse = llvm::dyn_cast<clang::ConceptSpecializationExpr>(node)) {
        if (const auto *concept_decl = cse->getNamedConcept())
            out.push_back(concept_decl->getQualifiedNameAsString());
    }
    for (const clang::Stmt *child : node->children())
        collect_concept_references(child, out);
}

/*
 * Retrieves the default value of the passed in type template parameter as a string.
 *
 * The default value of a type template parameter is always a type,
 * and its stringified representation will be return as the fully
 * qualified version of the type.
 *
 * If the parameter has no default value the empty string will be returned.
 */
static std::string get_default_value_initializer_as_string(const clang::TemplateTypeParmDecl* parameter) {
#if LIBCLANG_VERSION_MAJOR >= 19
    return (parameter && parameter->hasDefaultArgument()) ?
                get_fully_qualified_type_name(parameter->getDefaultArgument().getArgument().getAsType(), parameter->getASTContext()) :
                "";
#else
    return (parameter && parameter->hasDefaultArgument()) ?
                get_fully_qualified_type_name(parameter->getDefaultArgument(), parameter->getASTContext()) :
                "";
#endif

}

/*
 * Retrieves the default value of the passed in non-type template parameter as a string.
 *
 * The default value of a non-type template parameter is an expression
 * and its stringified representation will be return as it was written
 * in the original code.
 *
 * If the parameter as no default value the empty string will be returned.
 */
static std::string get_default_value_initializer_as_string(const clang::NonTypeTemplateParmDecl* parameter) {
#if LIBCLANG_VERSION_MAJOR >= 19
    return (parameter && parameter->hasDefaultArgument()) ?
        get_expression_as_string(parameter->getDefaultArgument().getSourceExpression(), parameter->getASTContext()) : "";
#else
    return (parameter && parameter->hasDefaultArgument()) ?
        get_expression_as_string(parameter->getDefaultArgument(), parameter->getASTContext()) : "";
#endif

}

/*
 * Retrieves the default value of the passed in template template parameter as a string.
 *
 * The default value of a template template parameter is a template
 * name and its stringified representation will be returned as a fully
 * qualified version of that name.
 *
 * If the parameter as no default value the empty string will be returned.
 */
static std::string get_default_value_initializer_as_string(const clang::TemplateTemplateParmDecl* parameter) {
    std::string default_value{};

    if (parameter && parameter->hasDefaultArgument()) {
        const clang::TemplateName template_name = parameter->getDefaultArgument().getArgument().getAsTemplate();

        llvm::raw_string_ostream ss{default_value};
        template_name.print(ss, parameter->getASTContext().getPrintingPolicy(), clang::TemplateName::Qualified::AsWritten);
    }

    return default_value;
}

/*
 * Retrieves the default value of the passed in function parameter as
 * a string.
 *
 * The default value of a function parameter is an expression and its
 * stringified representation will be returned as it was written in
 * the original code.
 *
 * If the parameter as no default value or Clang was not able to yet
 * parse it at this time the empty string will be returned.
 */
static std::string get_default_value_initializer_as_string(const clang::ParmVarDecl* parameter) {
    if (!parameter || !parameter->hasDefaultArg() || parameter->hasUnparsedDefaultArg())
        return "";

    return get_expression_as_string(
        parameter->hasUninstantiatedDefaultArg() ? parameter->getUninstantiatedDefaultArg() : parameter->getDefaultArg(),
        parameter->getASTContext()
    );
}

/*
 * Retrieves the default value of the passed in declaration, based on
 * its concrete type, as a string.
 *
 * If the declaration is a nullptr or the concrete type of the
 * declaration is not a supported one, the returned string will be the
 * empty string.
 */
static std::string get_default_value_initializer_as_string(const clang::NamedDecl* declaration) {
    if (!declaration) return "";

    if (auto type_template_parameter = llvm::dyn_cast<clang::TemplateTypeParmDecl>(declaration))
        return get_default_value_initializer_as_string(type_template_parameter);

    if (auto non_type_template_parameter = llvm::dyn_cast<clang::NonTypeTemplateParmDecl>(declaration))
        return get_default_value_initializer_as_string(non_type_template_parameter);

    if (auto template_template_parameter = llvm::dyn_cast<clang::TemplateTemplateParmDecl>(declaration)) {
        return get_default_value_initializer_as_string(template_template_parameter);
    }

    if (auto function_parameter = llvm::dyn_cast<clang::ParmVarDecl>(declaration)) {
        return get_default_value_initializer_as_string(function_parameter);
    }

    return "";
}

/*!
   Call clang_visitChildren on the given cursor with the lambda as a callback
   T can be any functor that is callable with a CXCursor parameter and returns a CXChildVisitResult
   (in other word compatible with function<CXChildVisitResult(CXCursor)>
 */
template<typename T>
bool visitChildrenLambda(CXCursor cursor, T &&lambda)
{
    CXCursorVisitor visitor = [](CXCursor c, CXCursor,
                                 CXClientData client_data) -> CXChildVisitResult {
        return (*static_cast<T *>(client_data))(c);
    };
    return clang_visitChildren(cursor, visitor, &lambda);
}

/*!
    convert a CXString to a QString, and dispose the CXString
 */
static QString fromCXString(CXString &&string)
{
    QString ret = QString::fromUtf8(clang_getCString(string));
    clang_disposeString(string);
    return ret;
}

/*
 * Unwraps ElaboratedType (LLVM <= 21 only) to find the first
 * TemplateSpecializationType at or just below the given type.
 *
 * This does not perform a general desugar walk. It handles the
 * specific sugar shape that Clang produces for type alias template
 * specializations used in Qt SFINAE patterns.
 */
static const clang::TemplateSpecializationType *find_template_specialization_through_sugar(
        const clang::Type *type)
{
    // Qt's deepest SFINAE alias nesting is 2–3 levels. The limit
    // guards against pathological types that could loop indefinitely.
    for (int depth = 0; depth < 10 && type; ++depth) {
        if (auto *tst = llvm::dyn_cast<clang::TemplateSpecializationType>(type))
            return tst;

#if LIBCLANG_VERSION_MAJOR < 22
        // LLVM <= 21 wraps TemplateSpecializationType in ElaboratedType
        if (auto *elaborated = llvm::dyn_cast<clang::ElaboratedType>(type)) {
            type = elaborated->getNamedType().getTypePtr();
            continue;
        }
#endif

        // Not a type we can unwrap further
        break;
    }

    return nullptr;
}

/*
 * Returns true if the given qualified name ends with "enable_if"
 * or "enable_if_t".
 */
static bool is_enable_if_name(const std::string &qualified_name)
{
    auto ends_with = [](const std::string &str, const std::string &suffix) {
        return str.size() >= suffix.size()
               && str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
    };

    return ends_with(qualified_name, "enable_if_t")
           || ends_with(qualified_name, "enable_if");
}

/*
 * Detects whether a non-type template parameter encodes a SFINAE
 * constraint via std::enable_if_t.
 *
 * Qt uses SFINAE constraints as unnamed non-type template parameters
 * with a default value of true, where the parameter type is a
 * type alias that resolves through enable_if_t. For example:
 *
 *     template <typename T, if_integral<T> = true>
 *
 * where if_integral<T> is an alias for
 * std::enable_if_t<std::is_integral_v<T>, bool>.
 *
 * Detection targets unnamed NTTPs specifically. Named non-type
 * template parameters are not treated as SFINAE constraints, even
 * if their type resolves through enable_if_t, because named
 * parameters carry explicit meaning that should be preserved in
 * the rendered signature. A default value is not required — \fn
 * commands often omit the "= true" default.
 *
 * After finding the outermost TemplateSpecializationType (unwrapping
 * ElaboratedType on LLVM <= 21), the detection desugars inward to
 * verify that enable_if or enable_if_t appears in the chain.
 */
static std::optional<SfinaeConstraint> detect_sfinae_constraint(
        const clang::NonTypeTemplateParmDecl *param)
{
    if (!param->getName().empty())
        return std::nullopt;

    auto policy = param->getASTContext().getPrintingPolicy();

    const clang::Type *type = param->getType().getTypePtr();

    auto *alias_type = find_template_specialization_through_sugar(type);
    if (!alias_type) {
        // Heuristic fallback for dependent nested-alias cases. When
        // the outer template parameter is dependent, Clang represents
        // the type as DependentNameType rather than
        // TemplateSpecializationType, so the sugar chain cannot be
        // walked to verify enable_if. For example:
        //
        //   template <class T>
        //   template <typename X, QPointer<T>::if_convertible<X> = true>
        //
        // Clang cannot resolve QPointer<T>::if_convertible<X> because
        // T is dependent. The fallback requires both a default value
        // (SFINAE parameters always have one — the caller never
        // provides the argument) and angle brackets in the printed
        // type name (indicating a template specialization applied to
        // type parameters).
        if (!param->hasDefaultArgument())
            return std::nullopt;

        std::string type_name = param->getType().getAsString(policy);
        if (type_name.find('<') != std::string::npos)
            return SfinaeConstraint{ std::move(type_name) };

        return std::nullopt;
    }

    auto *alias_decl = alias_type->getTemplateName().getAsTemplateDecl();
    if (!alias_decl)
        return std::nullopt;

    // Walk the sugar chain to verify enable_if / enable_if_t is present
    bool found_enable_if = false;
    const clang::Type *sugar = alias_type->desugar().getTypePtr();

    for (int depth = 0; depth < 10 && sugar; ++depth) {
        auto *tst = find_template_specialization_through_sugar(sugar);
        if (!tst)
            break;

        if (auto *decl = tst->getTemplateName().getAsTemplateDecl()) {
            if (is_enable_if_name(decl->getQualifiedNameAsString())) {
                found_enable_if = true;
                break;
            }
        }

        sugar = tst->desugar().getTypePtr();
    }

    if (!found_enable_if)
        return std::nullopt;

    // Print from the original QualType (not the unwrapped TST) to
    // preserve scope qualification. On LLVM <= 21 the ElaboratedType
    // sugar carries the namespace qualifier; on LLVM 22+ the qualifier
    // is embedded in the type name directly. The printed output is
    // the same either way.
    return SfinaeConstraint{
        param->getType().getAsString(policy)
    };
}

/*
 * Returns an intermediate representation that models the the given
 * template declaration.
 */
static RelaxedTemplateDeclaration get_template_declaration(const clang::TemplateDecl* template_declaration) {
    assert(template_declaration);

    RelaxedTemplateDeclaration template_declaration_ir{};

    auto template_parameters = template_declaration->getTemplateParameters();
    for (auto template_parameter : template_parameters->asArray()) {
        auto kind{RelaxedTemplateParameter::Kind::TypeTemplateParameter};
        std::string type{};

        std::optional<SfinaeConstraint> sfinae{};

        if (auto non_type_template_parameter = llvm::dyn_cast<clang::NonTypeTemplateParmDecl>(template_parameter)) {
            kind = RelaxedTemplateParameter::Kind::NonTypeTemplateParameter;
            type = get_fully_qualified_type_name(non_type_template_parameter->getType(), non_type_template_parameter->getASTContext());

            // REMARK: QDoc uses this information to match a user
            // provided documentation (for example from an "\fn"
            // command) with a `Node` that was extracted from the
            // code-base.
            //
            // Due to how QDoc obtains an AST for documentation that
            // is provided by the user, there might be a mismatch in
            // the type of certain non type template parameters.
            //
            // QDoc generally builds a fake out-of-line definition for
            // a callable provided through an "\fn" command, when it
            // needs to match it.
            // In that context, certain type names may be dependent
            // names, while they may not be when the element they
            // represent is extracted from the code-base.
            //
            // This in turn makes their stringified representation
            // different in the two contextes, as a dependent name may
            // require the "typename" keyword to precede it.
            //
            // Since QDoc uses a very simplified model, and it
            // generally doesn't need care about the exact name
            // resolution rules for C++, since it passes by
            // Clang-validated data, we remove the "typename" keyword
            // if it prefixes the type representation, so that it
            // doesn't impact the matching procedure..

            // KLUDGE: Waiting for C++20 to avoid the conversion.
            //         Doesn't really impact performance in a
            //         meaningful way so it can be kept while waiting.
            if (QString::fromStdString(type).startsWith("typename ")) type.erase(0, std::string("typename ").size());

            sfinae = detect_sfinae_constraint(non_type_template_parameter);
        }

        auto template_template_parameter = llvm::dyn_cast<clang::TemplateTemplateParmDecl>(template_parameter);
        if (template_template_parameter) kind = RelaxedTemplateParameter::Kind::TemplateTemplateParameter;

        template_declaration_ir.parameters.push_back({
            kind,
            template_parameter->isTemplateParameterPack(),
            {
                std::move(type),
                template_parameter->getNameAsString(),
                get_default_value_initializer_as_string(template_parameter)
            },
            (template_template_parameter ?
                std::optional<TemplateDeclarationStorage>(TemplateDeclarationStorage{
                    get_template_declaration(template_template_parameter).parameters
                }) : std::nullopt),
            std::move(sfinae),
            std::nullopt
        });

        // Direct concept-on-template-parameter form, such as
        // \c {template<Sortable T>}. The constraint hangs off the
        // \c {TemplateTypeParmDecl} rather than appearing in a requires clause.
        // The constraint's named concept is reachable as a \c {NamedDecl}, so
        // its qualified name is available via getQualifiedNameAsString().
        //
        // Scope note: this extracts the type-template-parameter form only.
        // A constrained-auto non-type template parameter, such as
        // \c {template <Integral auto N>}, surfaces as a NonTypeTemplateParmDecl
        // whose type contains a constrained AutoType, and is not covered here.
        if (const auto *type_template_parameter =
                llvm::dyn_cast<clang::TemplateTypeParmDecl>(template_parameter)) {
            if (type_template_parameter->hasTypeConstraint()) {
                if (const clang::TypeConstraint *constraint =
                        type_template_parameter->getTypeConstraint()) {
                    if (const clang::NamedDecl *concept_decl =
                            constraint->getNamedConcept()) {
                        template_declaration_ir.referenced_concepts.push_back(
                                concept_decl->getQualifiedNameAsString());
                        template_declaration_ir.parameters.back().concept_name =
                                concept_decl->getQualifiedNameAsString();
                    }
                }
            }
        }
    }

    // Collect the explicit requires clause first, if present.
    std::string explicit_requires;
    if (const clang::Expr *requires_clause = template_parameters->getRequiresClause()) {
        explicit_requires = QString::fromStdString(get_expression_as_string(
                requires_clause, template_declaration->getASTContext())).simplified().toStdString();
        collect_concept_references(requires_clause,
                                   template_declaration_ir.referenced_concepts);
    }

    // Synthesize a requires clause from detected SFINAE constraints.
    // SFINAE parameters are annotated but kept in the parameter list
    // so that \fn matching (which compares parameter counts and types)
    // still works when detection succeeds on one path but not the
    // other. Rendering functions skip annotated parameters and emit
    // the synthesized requires clause instead.
    {
        std::string synthesized;
        const auto &params = template_declaration_ir.parameters;

        for (const auto &param : params) {
            if (param.sfinae_constraint) {
                if (!synthesized.empty())
                    synthesized += " && ";
                synthesized += param.sfinae_constraint->alias_with_args;
            }
        }

        // Combine synthesized SFINAE constraints with explicit requires
        // clause when both are present. The explicit clause is wrapped
        // in parentheses to preserve its precedence.
        if (!synthesized.empty() && !explicit_requires.empty())
            template_declaration_ir.requires_clause = synthesized + " && (" + explicit_requires + ")";
        else if (!synthesized.empty())
            template_declaration_ir.requires_clause = std::move(synthesized);
        else if (!explicit_requires.empty())
            template_declaration_ir.requires_clause = std::move(explicit_requires);
    }

    {
        auto &refs = template_declaration_ir.referenced_concepts;
        std::sort(refs.begin(), refs.end());
        refs.erase(std::unique(refs.begin(), refs.end()), refs.end());
    }

    return template_declaration_ir;
}

/*!
    convert a CXSourceLocation to a qdoc Location
 */
static Location fromCXSourceLocation(CXSourceLocation location)
{
    unsigned int line, column;
    CXString file;
    clang_getPresumedLocation(location, &file, &line, &column);
    Location l(fromCXString(std::move(file)));
    l.setColumnNo(column);
    l.setLineNo(line);
    return l;
}

/*!
    convert a CX_CXXAccessSpecifier to Node::Access
 */
static Access fromCX_CXXAccessSpecifier(CX_CXXAccessSpecifier spec)
{
    switch (spec) {
    case CX_CXXPrivate:
        return Access::Private;
    case CX_CXXProtected:
        return Access::Protected;
    case CX_CXXPublic:
        return Access::Public;
    default:
        return Access::Public;
    }
}

/*!
   Returns the spelling in the file for a source range
 */

struct FileCacheEntry
{
    QByteArray fileName;
    QByteArray content;
};

static inline QString fromCache(const QByteArray &cache,
                                unsigned int offset1, unsigned int offset2)
{
    return QString::fromUtf8(cache.mid(offset1, offset2 - offset1));
}

static QString readFile(CXFile cxFile, unsigned int offset1, unsigned int offset2)
{
    using FileCache = QList<FileCacheEntry>;
    static FileCache cache;

    CXString cxFileName = clang_getFileName(cxFile);
    const QByteArray fileName = clang_getCString(cxFileName);
    clang_disposeString(cxFileName);

    for (const auto &entry : std::as_const(cache)) {
        if (fileName == entry.fileName)
            return fromCache(entry.content, offset1, offset2);
    }

    QFile file(QString::fromUtf8(fileName));
    if (file.open(QIODeviceBase::ReadOnly)) { // binary to match clang offsets
        FileCacheEntry entry{std::move(fileName), file.readAll()};
        cache.prepend(entry);
        while (cache.size() > 5)
            cache.removeLast();
        return fromCache(entry.content, offset1, offset2);
    }
    return {};
}

static QString getSpelling(CXSourceRange range)
{
    auto start = clang_getRangeStart(range);
    auto end = clang_getRangeEnd(range);
    CXFile file1, file2;
    unsigned int offset1, offset2;
    clang_getFileLocation(start, &file1, nullptr, nullptr, &offset1);
    clang_getFileLocation(end, &file2, nullptr, nullptr, &offset2);

    if (file1 != file2 || offset2 <= offset1)
        return QString();

    return readFile(file1, offset1, offset2);
}

/*!
  Returns the function name from a given cursor representing a
  function declaration. This is usually clang_getCursorSpelling, but
  not for the conversion function in which case it is a bit more complicated
 */
QString functionName(CXCursor cursor)
{
    if (clang_getCursorKind(cursor) == CXCursor_ConversionFunction) {
        // For a CXCursor_ConversionFunction we don't want the spelling which would be something
        // like "operator type-parameter-0-0" or "operator unsigned int". we want the actual name as
        // spelled;
        auto conversion_declaration =
                static_cast<const clang::CXXConversionDecl*>(get_cursor_declaration(cursor));

        return QLatin1String("operator ") + QString::fromStdString(get_fully_qualified_type_name(
            conversion_declaration->getConversionType(),
            conversion_declaration->getASTContext()
        ));
    }

    QString name = fromCXString(clang_getCursorSpelling(cursor));

    // Remove template stuff from constructor and destructor but not from operator<
    auto ltLoc = name.indexOf('<');
    if (ltLoc > 0 && !name.startsWith("operator<"))
        name = name.left(ltLoc);
    return name;
}

/*!
  Reconstruct the qualified path name of a function that is
  being overridden.
 */
static QString reconstructQualifiedPathForCursor(CXCursor cur)
{
    QString path;
    auto kind = clang_getCursorKind(cur);
    while (!clang_isInvalid(kind) && kind != CXCursor_TranslationUnit) {
        switch (kind) {
        case CXCursor_Namespace:
        case CXCursor_StructDecl:
        case CXCursor_ClassDecl:
        case CXCursor_UnionDecl:
        case CXCursor_ClassTemplate:
            path.prepend("::");
            path.prepend(fromCXString(clang_getCursorSpelling(cur)));
            break;
        case CXCursor_FunctionDecl:
        case CXCursor_FunctionTemplate:
        case CXCursor_CXXMethod:
        case CXCursor_Constructor:
        case CXCursor_Destructor:
        case CXCursor_ConversionFunction:
            path = functionName(cur);
            break;
        default:
            break;
        }
        cur = clang_getCursorSemanticParent(cur);
        kind = clang_getCursorKind(cur);
    }
    return path;
}

/*!
  \internal

  Extract a class name from a Clang parameter type, stripping references,
  pointers, and qualifiers. Returns \c {std::nullopt} if the type doesn't
  represent a class.
 */
static std::optional<QString> classNameFromParameterType(clang::QualType param_type)
{
    param_type = param_type.getNonReferenceType();
    while (param_type->isPointerType())
        param_type = param_type->getPointeeType();
    param_type = param_type.getUnqualifiedType();

    if (param_type->isBuiltinType())
        return std::nullopt;

    if (const auto *record_type = param_type->getAs<clang::RecordType>()) {
        if (const auto *record_decl = record_type->getDecl())
            return QString::fromStdString(record_decl->getQualifiedNameAsString());
    }

    // The type may be incomplete (forward-declared or unknown during \fn parsing).
    // Extract the class name from the type spelling if it looks like a class.
    QString class_name = QString::fromStdString(param_type.getAsString());
    class_name.remove("const "_L1).remove("volatile "_L1);
    class_name.remove("class "_L1).remove("struct "_L1);
    class_name = class_name.trimmed();

    if (class_name.isEmpty() || class_name.contains('('_L1) || class_name.contains('['_L1))
        return std::nullopt;

    // Strip template arguments (e.g. "QList<MyClass>" becomes "QList") as
    // hidden friends are declared in the primary type.
    if (auto angle = class_name.indexOf('<'_L1); angle > 0)
        class_name.truncate(angle);

    return class_name;
}

/*!
  \internal

  Search for hidden friend candidates by inspecting parameter types.
  When a \fn command uses unqualified syntax for a hidden friend, the
  initial name lookup won't find it because hidden friends are stored
  under their enclosing class, not in the global namespace. This
  function examines the parameter types of \a func_decl to locate
  classes that may contain hidden friends with matching names.

  Appends any found hidden friend nodes to \a candidates.
 */
static void findHiddenFriendCandidates(QDocDatabase *qdb, const QString &funcName,
                                       const clang::FunctionDecl *func_decl, NodeVector &candidates)
{
    QSet<ClassNode *> searched_classes;
    for (const auto *param : func_decl->parameters()) {
        auto class_name = classNameFromParameterType(param->getType());
        if (!class_name)
            continue;

        auto *class_node = qdb->findClassNode(class_name->split("::"_L1));
        if (!class_node || searched_classes.contains(class_node))
            continue;

        searched_classes.insert(class_node);
        NodeVector class_candidates;
        class_node->findChildren(funcName, class_candidates);

        for (Node *candidate : class_candidates) {
            if (!candidate->isFunction(Genus::CPP))
                continue;
            if (static_cast<FunctionNode *>(candidate)->isHiddenFriend())
                candidates.append(candidate);
        }
    }
}

/*
  How a cursor is to be interpreted by findNodeForCursor().
 */
enum class NodeLookupMode
{
    // Lookup of a declaration while parsing a header or source file.
    Declaration,

    // Lookup of a function signature written in a \fn command.
    FnCommand
};

/*
  How a function signature is to be matched by functionSignatureMatches().
 */
enum class FnSignatureMatchMode
{
    // Ordinary matching: a genuine function template matches a signature
    // with a structurally substitutable leading template declaration, and
    // a non-template function matches a non-template signature.
    Ordinary,

    // A \fn command may rename the genuine function template's binders too.
    // Declaration lookup retains its Q_QDOC spelling-based compatibility.
    FnCommand,

    // The restricted hidden-friend-in-class-template interpretation of a
    // \fn command: in addition to the ordinary rules, a non-template
    // hidden friend in a class template matches a function template
    // signature whose leading template declaration describes the enclosing
    // class's template parameters, with the parameter names unified
    // positionally.
    HiddenFriendInClassTemplate
};

/*
  Returns the type that \a parameter contributes to its function's type.

  C++ drops top-level cv-qualifiers from parameter types, so
  \c {void f(const int)} and \c {void f(int)} declare the same function.
  Array element qualifiers become pointee qualifiers when the array decays,
  so array types are kept intact. Use this type only for lookup; recorded
  and rendered spellings keep the declared qualifiers.
 */
static clang::QualType parameterLookupType(const clang::ParmVarDecl *parameter)
{
    const clang::QualType type = parameter->getOriginalType();
    return type->isArrayType() ? type : type.getUnqualifiedType();
}

// One parsed signature is compared with many candidates. Keep its Clang data
// and lazily computed spellings together for the lifetime of that lookup.
struct FunctionCursorSignature
{
    CXCursor cursor;
    const clang::FunctionDecl *declaration;
    int numArgs;
    bool isVariadic;
    std::optional<RelaxedTemplateDeclaration> templateDeclaration;
    QVarLengthArray<QString, 20> argumentSpellings;
    QVarLengthArray<QString, 20> canonicalSpellings;
    QByteArray templateParameterKey;
    QList<QByteArray> templateTypeKeys;

    QString typeSpelling(int index)
    {
        if (argumentSpellings.size() <= index)
            argumentSpellings.resize(index + 1);
        if (argumentSpellings.at(index).isEmpty()) {
            argumentSpellings[index] = QString::fromStdString(get_fully_qualified_type_name(
                    declaration->getParamDecl(index)->getOriginalType(), declaration->getASTContext()));
        }
        return argumentSpellings.at(index);
    }

    QString canonicalTypeSpelling(int index)
    {
        if (canonicalSpellings.size() <= index)
            canonicalSpellings.resize(index + 1);
        if (canonicalSpellings.at(index).isEmpty()) {
            canonicalSpellings[index] = QString::fromStdString(get_fully_qualified_type_name(
                    parameterLookupType(declaration->getParamDecl(index)).getCanonicalType(),
                    declaration->getASTContext()));
        }
        return canonicalSpellings.at(index);
    }
};

/*!
  \internal

  Returns \c true if the candidate \a fn matches the parsed \a signature.

  Ordinary matching preserves declaration lookup, including Q_QDOC
  signatures. The hidden-friend mode additionally interprets the leading
  template declaration as enclosing-class context and compares parameter
  types using owned, binder-aware keys from Clang's canonical types.
 */
static bool functionSignatureMatches(FunctionNode *fn, FunctionCursorSignature &signature,
                                     FnSignatureMatchMode matchMode)
{
    const auto cur = signature.cursor;
    const auto *function_declaration = signature.declaration;
    int numArg = signature.numArgs;
    const bool isVariadic = signature.isVariadic;
    const auto &relaxed_template_declaration = signature.templateDeclaration;
    const bool compareTemplateTypes = matchMode == FnSignatureMatchMode::FnCommand
            && fn->templateDecl() && relaxed_template_declaration
            && !fn->templateParameterKey().isEmpty() && !signature.templateParameterKey.isEmpty();
    if (compareTemplateTypes && fn->templateParameterKey() != signature.templateParameterKey)
        return false;
    bool compareHiddenFriendTypes = false;
    if (!fn->templateDecl() && relaxed_template_declaration) {
        if (matchMode != FnSignatureMatchMode::HiddenFriendInClassTemplate || !fn->isHiddenFriend())
            return false;

        auto *enclosing = fn->parent();
        if (!enclosing || !enclosing->isClassNode())
            return false;
        const auto &classTemplateDecl = static_cast<ClassNode *>(enclosing)->templateDecl();
        if (!classTemplateDecl || fn->templateParameterKey().isEmpty()
                || fn->templateParameterKey() != signature.templateParameterKey)
            return false;

        compareHiddenFriendTypes = true;
    } else if (fn->templateDecl() && !relaxed_template_declaration) {
        return false;
    } else if (fn->templateDecl() && relaxed_template_declaration) {
        if (!compareTemplateTypes
                && !are_template_declarations_substitutable(*fn->templateDecl(), *relaxed_template_declaration))
            return false;
    }

    const Parameters &parameters = fn->parameters();

    if (parameters.count() != numArg + isVariadic) {
        // Ignore possible last argument of type QPrivateSignal as it may have been dropped
        if (numArg > 0 && parameters.isPrivateSignal()
                && (parameters.isEmpty() || !parameters.last().type().endsWith(
                        "QPrivateSignal"_L1))) {
            if (parameters.count() != --numArg + isVariadic)
                return false;
        } else {
            return false;
        }
    }

    if (fn->isConst() != bool(clang_CXXMethod_isConst(cur)))
        return false;

    if (isVariadic && parameters.last().type() != "..."_L1)
        return false;

    if (fn->isRef() != (clang_Type_getCXXRefQualifier(clang_getCursorType(cur)) == CXRefQualifier_LValue))
        return false;

    if (fn->isRefRef() != (clang_Type_getCXXRefQualifier(clang_getCursorType(cur)) == CXRefQualifier_RValue))
        return false;

    bool typesDiffer = false;
    for (int i = 0; i < numArg; ++i) {
        auto *paramDecl = function_declaration->getParamDecl(i);
        auto paramType = paramDecl->getOriginalType();

        if (compareHiddenFriendTypes || compareTemplateTypes) {
#if LIBCLANG_VERSION_MAJOR >= 21
            if (compareHiddenFriendTypes && function_declaration->getTrailingRequiresClause().ConstraintExpr)
#else
            if (compareHiddenFriendTypes && function_declaration->getTrailingRequiresClause())
#endif
                return false;
            const auto &recordedKeys = fn->templateParameterTypeKeys();
            if (i < recordedKeys.size() && i < signature.templateTypeKeys.size()
                    && !recordedKeys.at(i).isEmpty() && !signature.templateTypeKeys.at(i).isEmpty()) {
                if (recordedKeys.at(i) != signature.templateTypeKeys.at(i))
                    return false;
                continue;
            }
            // Unsupported types retain ordinary matching, but the restricted
            // hidden-friend convention must never guess their equivalence.
            if (compareHiddenFriendTypes)
                return false;
        }

        QString recordedType = parameters.at(i).type();
        QString typeSpelling = signature.typeSpelling(i);

        typesDiffer = recordedType != typeSpelling;

        // Retry with a canonical type spelling unless the parameter is a bare
        // template type parameter, such as T but not const T& or MyContainer<T>.
        // Wrapped forms are safe because both sides of the comparison are
        // canonicalized in the same way. Exclude bare TemplateTypeParmType
        // because canonicalization removes the spelled Q_QDOC template
        // parameter name and can make distinct Q_QDOC-declared signatures
        // appear identical during matching.
        if (typesDiffer) {
            const bool isBareTemplateTypeParm =
                    paramType.getTypePtrOrNull()
                    && llvm::isa<clang::TemplateTypeParmType>(paramType.getTypePtr());
            if (!isBareTemplateTypeParm) {
                QStringView canonicalType = parameters.at(i).canonicalType();
                // An empty canonical type means that the recorded spelling
                // already names the canonical lookup type.
                if (canonicalType.isEmpty())
                    canonicalType = recordedType;
                typesDiffer = canonicalType != signature.canonicalTypeSpelling(i);
            }
        }

        if (typesDiffer) {
            break;
        }
    }

    return !typesDiffer;
}

static Node *findNodeForCursor(QDocDatabase *qdb, CXCursor cur);

// Function lookup has one result channel. Declaration lookup below adapts it
// to Node*, but the \fn path must carry ambiguity all the way to the parser.
static FnLookupResult findFunctionForCursor(QDocDatabase *qdb, CXCursor cur, NodeLookupMode mode)
{
    Node *p = findNodeForCursor(qdb, clang_getCursorSemanticParent(cur));
    if (!p || !p->isAggregate())
        return {};
    auto *parent = static_cast<Aggregate *>(p);
    NodeVector candidates;
    parent->findChildren(functionName(cur), candidates);
    // Hidden friends are recorded under their lexical parent in the database.
    const auto *cur_decl = get_cursor_declaration(cur);
    if (candidates.isEmpty() && cur_decl && cur_decl->getFriendObjectKind() != clang::Decl::FOK_None) {
        if (auto *lexical_parent = findNodeForCursor(qdb, clang_getCursorLexicalParent(cur));
                lexical_parent && lexical_parent->isAggregate() && lexical_parent != parent)
            static_cast<Aggregate *>(lexical_parent)->findChildren(functionName(cur), candidates);
    }

    // A broad same-named template must not suppress the hidden-friend search.
    const bool hasHiddenFriend = std::any_of(candidates.cbegin(), candidates.cend(), [](const Node *n) {
        return n->isFunction(Genus::CPP) && static_cast<const FunctionNode *>(n)->isHiddenFriend();
    });
    const auto *function_declaration = cur_decl ? cur_decl->getAsFunction() : nullptr;
    if (!hasHiddenFriend && function_declaration)
        findHiddenFriendCandidates(qdb, functionName(cur), function_declaration, candidates);
    if (candidates.isEmpty() || !function_declaration)
        return {};

    const auto funcType = clang_getCursorType(cur);
    FunctionCursorSignature signature{ cur, function_declaration, clang_getNumArgTypes(funcType),
                                       bool(clang_isFunctionTypeVariadic(funcType)), {}, {}, {}, {}, {} };
    if (clang_getCursorKind(cur) == CXCursor_FunctionTemplate) {
        const auto *functionTemplate = function_declaration->getDescribedFunctionTemplate();
        signature.templateDeclaration = get_template_declaration(functionTemplate);
        if (mode == NodeLookupMode::FnCommand) {
            signature.templateParameterKey = templateParameterKey(*functionTemplate->getTemplateParameters());
            for (const auto *param : function_declaration->parameters())
                signature.templateTypeKeys.append(hiddenFriendTypeKey(
                        parameterLookupType(param), *functionTemplate->getTemplateParameters()));
        }
    }

    return resolveFnLookupCandidates(candidates, [&](Node *candidate) {
        return candidate->isFunction(Genus::CPP)
                && functionSignatureMatches(static_cast<FunctionNode *>(candidate), signature,
                                            FnSignatureMatchMode::Ordinary);
    }, [&](Node *candidate) {
        return mode == NodeLookupMode::FnCommand && candidate->isFunction(Genus::CPP)
                && functionSignatureMatches(static_cast<FunctionNode *>(candidate), signature,
                                            FnSignatureMatchMode::FnCommand);
    }, [&](Node *candidate) {
        return mode == NodeLookupMode::FnCommand && signature.templateDeclaration
                && candidate->isFunction(Genus::CPP)
                && functionSignatureMatches(static_cast<FunctionNode *>(candidate), signature,
                                            FnSignatureMatchMode::HiddenFriendInClassTemplate);
    });
}

/*!
  Find the node in \a qdb corresponding to the declaration at \a cur.
  This declaration-only adapter deliberately does not enable \fn conventions.
 */
static Node *findNodeForCursor(QDocDatabase *qdb, CXCursor cur)
{
    auto kind = clang_getCursorKind(cur);
    if (clang_isInvalid(kind))
        return nullptr;
    if (kind == CXCursor_TranslationUnit)
        return qdb->primaryTreeRoot();

    switch (kind) {
    case CXCursor_FunctionDecl:
    case CXCursor_FunctionTemplate:
    case CXCursor_CXXMethod:
    case CXCursor_Constructor:
    case CXCursor_Destructor:
    case CXCursor_ConversionFunction:
        return findFunctionForCursor(qdb, cur, NodeLookupMode::Declaration).node();
    default:
        break;
    }

    Node *p = findNodeForCursor(qdb, clang_getCursorSemanticParent(cur));
    // Special case; if the cursor represents a template type|non-type|template parameter
    // and its semantic parent is a function, return a pointer to the function node.
    if (p && p->isFunction(Genus::CPP)) {
        switch (kind) {
        case CXCursor_TemplateTypeParameter:
        case CXCursor_NonTypeTemplateParameter:
        case CXCursor_TemplateTemplateParameter:
            return p;
        default:
            break;
        }
    }

    // ...otherwise, the semantic parent must be an Aggregate node.
    if (!p || !p->isAggregate())
        return nullptr;
    auto parent = static_cast<Aggregate *>(p);

    QString name;
    if (clang_Cursor_isAnonymous(cur)) {
        name = Utilities::uniqueIdentifier(
                fromCXSourceLocation(clang_getCursorLocation(cur)),
                QLatin1String("anonymous"));
    } else {
        name = fromCXString(clang_getCursorSpelling(cur));
    }
    switch (kind) {
    case CXCursor_Namespace:
        return parent->findNonfunctionChild(name, &Node::isNamespace);
    case CXCursor_StructDecl:
    case CXCursor_ClassDecl:
    case CXCursor_UnionDecl:
    case CXCursor_ClassTemplate:
        return parent->findNonfunctionChild(name, &Node::isClassNode);
    case CXCursor_EnumDecl:
        return parent->findNonfunctionChild(name, &Node::isEnumType);
    case CXCursor_FieldDecl:
    case CXCursor_VarDecl:
        return parent->findNonfunctionChild(name, &Node::isVariable);
    case CXCursor_TypedefDecl:
        return parent->findNonfunctionChild(name, &Node::isTypedef);
    default:
        return nullptr;
    }
}

static void setOverridesForFunction(FunctionNode *fn, CXCursor cursor)
{
    CXCursor *overridden;
    unsigned int numOverridden = 0;
    clang_getOverriddenCursors(cursor, &overridden, &numOverridden);
    for (uint i = 0; i < numOverridden; ++i) {
        QString path = reconstructQualifiedPathForCursor(overridden[i]);
        if (!path.isEmpty()) {
            fn->setOverride(true);
            fn->setOverridesThis(path);
            break;
        }
    }
    clang_disposeOverriddenCursors(overridden);
}

/*!
    \internal
    Auto-generates documentation for explicitly defaulted or deleted
    special member functions that don't already have documentation.
*/
static void autoGenerateSmfDoc(FunctionNode *fn, const QString &className)
{
    if (fn->hasDoc())
        return;
    if (!fn->isExplicitlyDefaulted() && !fn->isDeletedAsWritten())
        return;
    if (!fn->isSpecialMemberFunction())
        return;

    QString docSource;
    if (fn->isDtor()) {
        docSource = u"Destroys the instance of \\notranslate %1."_s.arg(className);
        if (fn->isVirtual())
            docSource += u" This destructor is virtual."_s;
    } else if (fn->isCtor()) {
        docSource = u"Default-constructs an instance of \\notranslate %1."_s.arg(className);
    } else if (fn->isCCtor()) {
        docSource = u"Copy-constructs an instance of \\notranslate %1."_s.arg(className);
    } else if (fn->isMCtor()) {
        docSource = u"Move-constructs an instance of \\notranslate %1."_s.arg(className);
    } else if (fn->isCAssign() || fn->isMAssign()) {
        const auto &params = fn->parameters();
        const QString other = (!params.isEmpty() && !params.at(0).name().isEmpty())
                ? params.at(0).name()
                : u"other"_s;
        docSource = fn->isCAssign()
                ? u"Copy-assigns \\a %1 to this \\notranslate %2 instance."_s.arg(other, className)
                : u"Move-assigns \\a %1 to this \\notranslate %2 instance."_s.arg(other, className);
    }

    if (docSource.isEmpty())
        return;

    if (fn->isDeletedAsWritten())
        docSource += u" This function is deleted."_s;

    static const QSet<QString> noMetaCommands;
    static const QSet<QString> noTopics;
    Doc doc(fn->location(), fn->location(), docSource, noMetaCommands, noTopics);
    doc.markAutoGenerated();
    fn->setDoc(doc);
}

class ClangVisitor
{
public:
    ClangVisitor(QDocDatabase *qdb, const std::set<Config::HeaderFilePath> &allHeaders,
                 const Config::InternalFilePatterns& internalFilePatterns)
        : qdb_(qdb), parent_(qdb->primaryTreeRoot()),
          internalFilePatterns_(internalFilePatterns)
    {
        std::transform(allHeaders.cbegin(), allHeaders.cend(), std::inserter(allHeaders_, allHeaders_.begin()),
                       [](const auto& header_file_path) -> const QString& { return header_file_path.filename; });
    }

    QDocDatabase *qdocDB() { return qdb_; }

    CXChildVisitResult visitChildren(CXCursor cursor)
    {
        auto ret = visitChildrenLambda(cursor, [&](CXCursor cur) {
            auto loc = clang_getCursorLocation(cur);
            if (clang_Location_isFromMainFile(loc))
                return visitSource(cur, loc);

            CXFile file;
            clang_getFileLocation(loc, &file, nullptr, nullptr, nullptr);
            bool isInteresting = false;
            auto it = isInterestingCache_.find(file);
            if (it != isInterestingCache_.end()) {
                isInteresting = *it;
            } else {
                QFileInfo fi(fromCXString(clang_getFileName(file)));
                // Match by file name in case of PCH/installed headers
                isInteresting = allHeaders_.find(fi.fileName()) != allHeaders_.end();
                isInterestingCache_[file] = isInteresting;
            }
            if (isInteresting) {
                return visitHeader(cur, loc);
            }

            return CXChildVisit_Continue;
        });
        return ret ? CXChildVisit_Break : CXChildVisit_Continue;
    }

    /*
      Not sure about all the possibilities, when the cursor
      location is not in the main file.
     */
    FnLookupResult visitFnArg(CXCursor cursor, bool &ignoreSignature)
    {
        FnLookupResult result;
        visitChildrenLambda(cursor, [&](CXCursor cur) {
            auto loc = clang_getCursorLocation(cur);
            if (clang_Location_isFromMainFile(loc))
                return visitFnSignature(cur, loc, result, ignoreSignature);
            return CXChildVisit_Continue;
        });
        return result;
    }

    Node *nodeForCommentAtLocation(CXSourceLocation loc, CXSourceLocation nextCommentLoc);

private:
    QmlNativeTypeAttribute detectQmlNativeTypeAttribute(CXCursor cursor);
    /*!
      SimpleLoc represents a simple location in the main source file,
      which can be used as a key in a QMap.
     */
    struct SimpleLoc
    {
        unsigned int line {}, column {};
        friend bool operator<(const SimpleLoc &a, const SimpleLoc &b)
        {
            return a.line != b.line ? a.line < b.line : a.column < b.column;
        }
    };
    /*!
      \variable ClangVisitor::declMap_
      Map of all the declarations in the source file so we can match them
      with a documentation comment.
     */
    QMap<SimpleLoc, CXCursor> declMap_;

    QDocDatabase *qdb_;
    Aggregate *parent_;
    std::set<QString> allHeaders_;
    QHash<CXFile, bool> isInterestingCache_; // doing a canonicalFilePath is slow, so keep a cache.
    const Config::InternalFilePatterns& internalFilePatterns_;

    /*!
        Returns true if the symbol should be ignored for the documentation.
     */
    bool ignoredSymbol(const QString &symbolName)
    {
        if (symbolName == QLatin1String("QPrivateSignal"))
            return true;
        // Ignore functions generated by property macros
        if (symbolName.startsWith("_qt_property_"))
            return true;
        // Ignore template argument deduction guides
        if (symbolName.startsWith("<deduction guide"))
            return true;
        return false;
    }

    CXChildVisitResult visitSource(CXCursor cursor, CXSourceLocation loc);
    CXChildVisitResult visitHeader(CXCursor cursor, CXSourceLocation loc);
    CXChildVisitResult visitFnSignature(CXCursor cursor, CXSourceLocation loc,
                                        FnLookupResult &result, bool &ignoreSignature);
    void processFunction(FunctionNode *fn, CXCursor cursor);
    bool parseProperty(const QString &spelling, const Location &loc);
    void readParameterNamesAndAttributes(FunctionNode *fn, CXCursor cursor);
    Aggregate *getSemanticParent(CXCursor cursor);
};

/*!
  Detects if a class cursor contains declarations specific to QML types:

  \details {QML_SINGLETON macro}
      Returns QmlNativeTypeAttribute::Singleton if the macro is detected.

      The \e QML_SINGLETON macro expands to multiple items including:
      \list
          \li \c {Q_CLASSINFO("QML.Singleton", "true")}
          \li \c {enum class QmlIsSingleton}
      \endlist
  \enddetails

  \details {QML_UNCREATABLE macro}
      Returns ClassNode::QmlNativeTypeAttribute::Uncreatable if the macro is detected.

      The \e QML_UNCREATABLE macro expands to multiple items including:
      \list
          \li \c {Q_CLASSINFO("QML.Creatable", "false")}
          \li \c {enum class QmlIsUncreatable}
      \endlist
  \enddetails

  This method looks for the above expansion artifacts to detect the macros.
  If no artifacts are found, returns QmlNativeTypeAttribute::None
  (that is, a standard instantiable QML type).
*/
QmlNativeTypeAttribute ClangVisitor::detectQmlNativeTypeAttribute(CXCursor cursor)
{
    QmlNativeTypeAttribute attr{ QmlNativeTypeAttribute::None };

    visitChildrenLambda(cursor, [&attr](CXCursor child) -> CXChildVisitResult {
        // Look for Q_CLASSINFO calls that indicate QML.Singleton or QML.Creatable = false
        if (clang_getCursorKind(child) == CXCursor_CallExpr) {
            CXSourceRange range = clang_getCursorExtent(child);
            QString sourceText = getSpelling(range);
            static const QRegularExpression qmlClassInfoPattern(
                    R"(Q_CLASSINFO\s*\(\s*["\']QML\.(Singleton|Creatable)["\']\s*,\s*["\'](true|false)["\']\s*\))");
            const auto match = qmlClassInfoPattern.match(sourceText);
            if (match.hasMatch()) {
                if (match.captured(1) == "Singleton"_L1 && match.captured(2) == "true"_L1) {
                    attr = QmlNativeTypeAttribute::Singleton;
                    return CXChildVisit_Break;
                } else if (match.captured(1) == "Creatable"_L1 && match.captured(2) == "false"_L1) {
                    attr = QmlNativeTypeAttribute::Uncreatable;
                    return CXChildVisit_Break;
                }
            }
        }

        // Also check for enum class QmlIsSingleton which is part of the macro expansion
        if (clang_getCursorKind(child) == CXCursor_EnumDecl) {
            QString spelling = fromCXString(clang_getCursorSpelling(child));
            if (spelling == "QmlIsSingleton"_L1) {
                attr = QmlNativeTypeAttribute::Singleton;
                return CXChildVisit_Break;
            } else if (spelling == "QmlIsUncreatable"_L1) {
                attr = QmlNativeTypeAttribute::Uncreatable;
                return CXChildVisit_Break;
            }
        }

        return CXChildVisit_Continue;
    });

    return attr;
}

/*!
  Visits a cursor in the .cpp file.
  This fills the declMap_
 */
CXChildVisitResult ClangVisitor::visitSource(CXCursor cursor, CXSourceLocation loc)
{
    auto kind = clang_getCursorKind(cursor);
    if (clang_isDeclaration(kind)) {
        SimpleLoc l;
        clang_getPresumedLocation(loc, nullptr, &l.line, &l.column);
        declMap_.insert(l, cursor);
        return CXChildVisit_Recurse;
    }
    return CXChildVisit_Continue;
}

/*!
  If the semantic and lexical parent cursors of \a cursor are
  not the same, find the Aggregate node for the semantic parent
  cursor and return it. Otherwise return the current parent.
 */
Aggregate *ClangVisitor::getSemanticParent(CXCursor cursor)
{
    CXCursor sp = clang_getCursorSemanticParent(cursor);
    CXCursor lp = clang_getCursorLexicalParent(cursor);
    if (!clang_equalCursors(sp, lp) && clang_isDeclaration(clang_getCursorKind(sp))) {
        Node *spn = findNodeForCursor(qdb_, sp);
        if (spn && spn->isAggregate()) {
            return static_cast<Aggregate *>(spn);
        }
    }
    return parent_;
}

CXChildVisitResult ClangVisitor::visitFnSignature(CXCursor cursor, CXSourceLocation,
                                                FnLookupResult &result, bool &ignoreSignature)
{
    switch (clang_getCursorKind(cursor)) {
    case CXCursor_Namespace:
        return CXChildVisit_Recurse;
    case CXCursor_FunctionDecl:
    case CXCursor_FunctionTemplate:
    case CXCursor_CXXMethod:
    case CXCursor_Constructor:
    case CXCursor_Destructor:
    case CXCursor_ConversionFunction: {
        ignoreSignature = false;
        result.reset();
        if (ignoredSymbol(functionName(cursor))) {
            ignoreSignature = true;
        } else {
            result = findFunctionForCursor(qdb_, cursor, NodeLookupMode::FnCommand);
            if (result.hasMatch()) {
                if (result.node()->isFunction(Genus::CPP)) {
                    auto *fn = static_cast<FunctionNode *>(result.node());
                    readParameterNamesAndAttributes(fn, cursor);

                    const clang::Decl* declaration = get_cursor_declaration(cursor);
                    assert(declaration);
                    if (const auto function_declaration = declaration->getAsFunction()) {
                        auto declaredReturnType = function_declaration->getDeclaredReturnType();
                        if (llvm::dyn_cast_if_present<clang::AutoType>(declaredReturnType.getTypePtrOrNull()))
                            fn->setDeclaredReturnType(QString::fromStdString(declaredReturnType.getAsString()));
                    }
                }
            } else if (!result.isAmbiguous()) { // Possibly an implicitly generated special member
                QString name = functionName(cursor);
                if (ignoredSymbol(name))
                    return CXChildVisit_Continue;
                Aggregate *semanticParent = getSemanticParent(cursor);
                if (semanticParent && semanticParent->isClass()) {
                    auto *candidate = new FunctionNode(nullptr, name);
                    processFunction(candidate, cursor);
                    if (!candidate->isSpecialMemberFunction()
                        || (candidate->isCtor() && !candidate->parameters().isEmpty())) {
                        delete candidate;
                        return CXChildVisit_Continue;
                    }
                    candidate->setImplicitlyGenerated(true);
                    semanticParent->addChild(candidate);
                    result.setMatched(candidate);
                }
            }
        }
        break;
    }
    default:
        break;
    }
    return CXChildVisit_Continue;
}

CXChildVisitResult ClangVisitor::visitHeader(CXCursor cursor, CXSourceLocation loc)
{
    auto kind = clang_getCursorKind(cursor);
#if LIBCLANG_VERSION_MAJOR < 18
    // LLVM <= 17 reports linkage specifications, such as extern "C",
    // as unexposed declarations
    if (kind == CXCursor_UnexposedDecl && llvm::isa<clang::LinkageSpecDecl>(get_cursor_declaration(cursor)))
        kind = CXCursor_LinkageSpec;
#endif

    switch (kind) {
    case CXCursor_TypeAliasTemplateDecl:
    case CXCursor_TypeAliasDecl: {
        const QString aliasName = fromCXString(clang_getCursorSpelling(cursor));
        QString aliasedType;

        const auto *templateDecl = (kind == CXCursor_TypeAliasTemplateDecl)
                                 ? llvm::dyn_cast<clang::TemplateDecl>(get_cursor_declaration(cursor))
                                 : nullptr;

        if (kind == CXCursor_TypeAliasTemplateDecl) {
            // For template aliases, get the underlying TypeAliasDecl from the TemplateDecl
            if (const auto *aliasTemplate = llvm::dyn_cast<clang::TypeAliasTemplateDecl>(templateDecl)) {
                if (const auto *aliasDecl = aliasTemplate->getTemplatedDecl()) {
                    clang::QualType underlyingType = aliasDecl->getUnderlyingType();
                    aliasedType = QString::fromStdString(underlyingType.getAsString());
                }
            }
        } else {
            // For non-template aliases, get the underlying type via C API
            const CXType aliasedCXType = clang_getTypedefDeclUnderlyingType(cursor);
            if (aliasedCXType.kind != CXType_Invalid) {
                aliasedType = fromCXString(clang_getTypeSpelling(aliasedCXType));
            }
        }

        if (!aliasedType.isEmpty()) {
            auto *ta = new TypeAliasNode(parent_, aliasName, aliasedType);
            ta->setAccess(fromCX_CXXAccessSpecifier(clang_getCXXAccessSpecifier(cursor)));
            ta->setLocation(fromCXSourceLocation(clang_getCursorLocation(cursor)));

            if (templateDecl)
                ta->setTemplateDecl(get_template_declaration(templateDecl));
        }
        return CXChildVisit_Continue;
    }
    case CXCursor_StructDecl:
    case CXCursor_UnionDecl:
        if (fromCXString(clang_getCursorSpelling(cursor)).isEmpty()) // anonymous struct or union
            return CXChildVisit_Continue;
        Q_FALLTHROUGH();
    case CXCursor_ClassTemplate:
        Q_FALLTHROUGH();
    case CXCursor_ClassDecl: {
        if (!clang_isCursorDefinition(cursor))
            return CXChildVisit_Continue;

        if (findNodeForCursor(qdb_, cursor)) // Was already parsed, probably in another TU
            return CXChildVisit_Continue;

        QString className = cleanAnonymousTypeName(fromCXString(clang_getCursorSpelling(cursor)));

        Aggregate *semanticParent = getSemanticParent(cursor);
        if (semanticParent && semanticParent->findNonfunctionChild(className, &Node::isClassNode)) {
            return CXChildVisit_Continue;
        }

        CXCursorKind actualKind = (kind == CXCursor_ClassTemplate) ?
                 clang_getTemplateCursorKind(cursor) : kind;

        NodeType type = NodeType::Class;
        if (actualKind == CXCursor_StructDecl)
            type = NodeType::Struct;
        else if (actualKind == CXCursor_UnionDecl)
            type = NodeType::Union;

        auto *classe = new ClassNode(type, semanticParent, className);
        classe->setAccess(fromCX_CXXAccessSpecifier(clang_getCXXAccessSpecifier(cursor)));

        auto location = fromCXSourceLocation(clang_getCursorLocation(cursor));
        classe->setLocation(location);

        if (!internalFilePatterns_.exactMatches.isEmpty() || !internalFilePatterns_.globPatterns.isEmpty()
            || !internalFilePatterns_.regexPatterns.isEmpty()) {
            if (Config::matchesInternalFilePattern(location.filePath(), internalFilePatterns_))
                classe->setStatus(Status::Internal);
        }

        classe->setAnonymous(clang_Cursor_isAnonymous(cursor));
        classe->setQmlNativeTypeAttribute(detectQmlNativeTypeAttribute(cursor));

        if (kind == CXCursor_ClassTemplate) {
            auto template_declaration = llvm::dyn_cast<clang::TemplateDecl>(get_cursor_declaration(cursor));
            classe->setTemplateDecl(get_template_declaration(template_declaration));
        }

        QScopedValueRollback<Aggregate *> setParent(parent_, classe);
        return visitChildren(cursor);
    }
    case CXCursor_CXXBaseSpecifier: {
        if (!parent_->isClassNode())
            return CXChildVisit_Continue;
        auto access = fromCX_CXXAccessSpecifier(clang_getCXXAccessSpecifier(cursor));
        auto type = clang_getCursorType(cursor);
        auto baseCursor = clang_getTypeDeclaration(type);
        auto baseNode = findNodeForCursor(qdb_, baseCursor);
        auto classe = static_cast<ClassNode *>(parent_);
        if (baseNode == nullptr || !baseNode->isClassNode()) {
            QString bcName = reconstructQualifiedPathForCursor(baseCursor);
            classe->addUnresolvedBaseClass(access,
                                           bcName.split(QLatin1String("::"), Qt::SkipEmptyParts));
            return CXChildVisit_Continue;
        }
        auto baseClasse = static_cast<ClassNode *>(baseNode);
        classe->addResolvedBaseClass(access, baseClasse);
        return CXChildVisit_Continue;
    }
    case CXCursor_Namespace: {
        QString namespaceName = fromCXString(clang_getCursorDisplayName(cursor));
        NamespaceNode *ns = nullptr;
        if (parent_)
            ns = static_cast<NamespaceNode *>(
                    parent_->findNonfunctionChild(namespaceName, &Node::isNamespace));
        if (!ns) {
            ns = new NamespaceNode(parent_, namespaceName);
            ns->setAccess(Access::Public);
            ns->setLocation(fromCXSourceLocation(clang_getCursorLocation(cursor)));
        }
        QScopedValueRollback<Aggregate *> setParent(parent_, ns);
        return visitChildren(cursor);
    }
    case CXCursor_LinkageSpec:
        return visitChildren(cursor);
    case CXCursor_FunctionTemplate:
        Q_FALLTHROUGH();
    case CXCursor_FunctionDecl:
    case CXCursor_CXXMethod:
    case CXCursor_Constructor:
    case CXCursor_Destructor:
    case CXCursor_ConversionFunction: {
        // Template instantiations belong to the template they come from.
        // Clang reports the ones it creates while parsing, such as a class
        // template's hidden friend used in a constant expression, as
        // top-level declarations. As root-level nodes, they would shadow the
        // real candidates in \fn lookup.
        if (const auto *declaration = get_cursor_declaration(cursor)->getAsFunction();
                declaration && declaration->isTemplateInstantiation())
            return CXChildVisit_Continue;

        if (findNodeForCursor(qdb_, cursor)) // Was already parsed, probably in another TU
            return CXChildVisit_Continue;
        QString name = functionName(cursor);
        if (ignoredSymbol(name))
            return CXChildVisit_Continue;
        // constexpr constructors generate also a global instance; ignore
        if (kind == CXCursor_Constructor && parent_ == qdb_->primaryTreeRoot())
            return CXChildVisit_Continue;

        auto *fn = new FunctionNode(parent_, name);
        CXSourceRange range = clang_Cursor_getCommentRange(cursor);
        if (!clang_Range_isNull(range)) {
            QString comment = getSpelling(range);
            if (comment.startsWith("//!")) {
                qsizetype tag = comment.indexOf(QChar('['));
                if (tag > 0) {
                    qsizetype end = comment.indexOf(QChar(']'), ++tag);
                    if (end > 0)
                        fn->setTag(comment.mid(tag, end - tag));
                }
            }
        }

        processFunction(fn, cursor);

        if (kind == CXCursor_FunctionTemplate) {
            auto template_declaration = get_cursor_declaration(cursor)->getAsFunction()->getDescribedFunctionTemplate();
            fn->setTemplateDecl(get_template_declaration(template_declaration));
        }

        if (!clang_Location_isInSystemHeader(loc))
            autoGenerateSmfDoc(fn, parent_->name());

        return CXChildVisit_Continue;
    }
#if CINDEX_VERSION >= 36
    case CXCursor_FriendDecl: {
        return visitChildren(cursor);
    }
#endif
    case CXCursor_EnumDecl: {
        auto *en = static_cast<EnumNode *>(findNodeForCursor(qdb_, cursor));
        if (en && en->items().size())
            return CXChildVisit_Continue; // Was already parsed, probably in another TU

        QString enumTypeName = fromCXString(clang_getCursorSpelling(cursor));

        if (clang_Cursor_isAnonymous(cursor)) {
            enumTypeName = "anonymous";
            // Generate a unique name to enable auto-tying doc comments in headers
            // to anonymous enum declarations
            if (Config::instance().get(CONFIG_DOCUMENTATIONINHEADERS).asBool())
                enumTypeName = Utilities::uniqueIdentifier(fromCXSourceLocation(clang_getCursorLocation(cursor)), enumTypeName);
            if (parent_ && (parent_->isClassNode() || parent_->isNamespace())) {
                Node *n = parent_->findNonfunctionChild(enumTypeName, &Node::isEnumType);
                if (n)
                    en = static_cast<EnumNode *>(n);
            }
        }
        if (!en) {
            en = new EnumNode(parent_, enumTypeName, clang_EnumDecl_isScoped(cursor));
            en->setAccess(fromCX_CXXAccessSpecifier(clang_getCXXAccessSpecifier(cursor)));
            en->setLocation(fromCXSourceLocation(clang_getCursorLocation(cursor)));
            en->setAnonymous(clang_Cursor_isAnonymous(cursor));
        }

        // Enum values
        visitChildrenLambda(cursor, [&](CXCursor cur) {
            if (clang_getCursorKind(cur) != CXCursor_EnumConstantDecl)
                return CXChildVisit_Continue;

            QString value;
            visitChildrenLambda(cur, [&](CXCursor cur) {
                if (clang_isExpression(clang_getCursorKind(cur))) {
                    value = getSpelling(clang_getCursorExtent(cur));
                    return CXChildVisit_Break;
                }
                return CXChildVisit_Continue;
            });
            if (value.isEmpty()) {
                QLatin1String hex("0x");
                if (!en->items().isEmpty() && en->items().last().value().startsWith(hex)) {
                    value = hex + QString::number(clang_getEnumConstantDeclValue(cur), 16);
                } else {
                    value = QString::number(clang_getEnumConstantDeclValue(cur));
                }
            }

            en->addItem(EnumItem(fromCXString(clang_getCursorSpelling(cur)), std::move(value)));
            return CXChildVisit_Continue;
        });
        return CXChildVisit_Continue;
    }
    case CXCursor_FieldDecl:
    case CXCursor_VarDecl: {
        if (findNodeForCursor(qdb_, cursor)) // Was already parsed, probably in another TU
            return CXChildVisit_Continue;

        auto value_declaration =
            llvm::dyn_cast<clang::ValueDecl>(get_cursor_declaration(cursor));
        assert(value_declaration);

        auto access = fromCX_CXXAccessSpecifier(clang_getCXXAccessSpecifier(cursor));
        auto var = new VariableNode(parent_, fromCXString(clang_getCursorSpelling(cursor)));

        var->setAccess(access);
        var->setLocation(fromCXSourceLocation(clang_getCursorLocation(cursor)));
        var->setLeftType(QString::fromStdString(get_fully_qualified_type_name(
            value_declaration->getType(),
            value_declaration->getASTContext()
        )));
        var->setStatic(kind == CXCursor_VarDecl && parent_->isClassNode());

        return CXChildVisit_Continue;
    }
    case CXCursor_TypedefDecl: {
        if (findNodeForCursor(qdb_, cursor)) // Was already parsed, probably in another TU
            return CXChildVisit_Continue;
        auto *td = new TypedefNode(parent_, fromCXString(clang_getCursorSpelling(cursor)));
        td->setAccess(fromCX_CXXAccessSpecifier(clang_getCXXAccessSpecifier(cursor)));
        td->setLocation(fromCXSourceLocation(clang_getCursorLocation(cursor)));
        // Search to see if this is a Q_DECLARE_FLAGS  (if the type is QFlags<ENUM>)
        visitChildrenLambda(cursor, [&](CXCursor cur) {
            if (clang_getCursorKind(cur) != CXCursor_TemplateRef
                || fromCXString(clang_getCursorSpelling(cur)) != QLatin1String("QFlags"))
                return CXChildVisit_Continue;
            // Found QFlags<XXX>
            visitChildrenLambda(cursor, [&](CXCursor cur) {
                if (clang_getCursorKind(cur) != CXCursor_TypeRef)
                    return CXChildVisit_Continue;
                auto *en =
                        findNodeForCursor(qdb_, clang_getTypeDeclaration(clang_getCursorType(cur)));
                if (en && en->isEnumType())
                    static_cast<EnumNode *>(en)->setFlagsType(td);
                return CXChildVisit_Break;
            });
            return CXChildVisit_Break;
        });
        return CXChildVisit_Continue;
    }
    default:
        if (clang_isDeclaration(kind) && parent_->isClassNode()) {
            // may be a property macro or a static_assert
            // which is not exposed from the clang API
            parseProperty(getSpelling(clang_getCursorExtent(cursor)),
                          fromCXSourceLocation(loc));
        }
        return CXChildVisit_Continue;
    }
}

void ClangVisitor::readParameterNamesAndAttributes(FunctionNode *fn, CXCursor cursor)
{
    Parameters &parameters = fn->parameters();
    // Visit the parameters and attributes
    int i = 0;
    visitChildrenLambda(cursor, [&](CXCursor cur) {
        auto kind = clang_getCursorKind(cur);
        if (kind == CXCursor_AnnotateAttr) {
            QString annotation = fromCXString(clang_getCursorDisplayName(cur));
            if (annotation == QLatin1String("qt_slot")) {
                fn->setMetaness(Metaness::Slot);
            } else if (annotation == QLatin1String("qt_signal")) {
                fn->setMetaness(Metaness::Signal);
            }
            if (annotation == QLatin1String("qt_invokable"))
                fn->setInvokable(true);
        } else if (kind == CXCursor_CXXOverrideAttr) {
            fn->setOverride(true);
        } else if (kind == CXCursor_ParmDecl) {
            if (i >= parameters.count())
                return CXChildVisit_Break; // Attributes comes before parameters so we can break.

            if (QString name = fromCXString(clang_getCursorSpelling(cur)); !name.isEmpty())
                parameters[i].setName(name);

            const clang::ParmVarDecl* parameter_declaration = llvm::dyn_cast<const clang::ParmVarDecl>(get_cursor_declaration(cur));
            Q_ASSERT(parameter_declaration);

            std::string default_value = get_default_value_initializer_as_string(parameter_declaration);

            if (!default_value.empty())
                parameters[i].setDefaultValue(QString::fromStdString(default_value));

            ++i;
        }
        return CXChildVisit_Continue;
    });
}

/*
  Follows \a location, a token in a macro expansion, to its place in the
  body of the expanded macro. For a token passed as a macro argument,
  that's where the macro's parameter appears.
*/
static clang::SourceLocation macroBodyLocation(const clang::SourceManager &sourceManager,
                                               clang::SourceLocation location)
{
    while (sourceManager.isMacroArgExpansion(location))
        location = sourceManager.getImmediateExpansionRange(location).getBegin();
    return location;
}

/*
  Returns \c true if the source text from \a location up to \a end may
  declare a function constexpr. That's the case if it contains a
  \c constexpr or \c consteval specifier, or a macro that might expand to
  one, other than the macro at \a readMacro, whose definition has been
  read already. Without an \a end, reads to the end of the line, which
  for a token in a macro definition is the end of the definition.
*/
static bool mayDeclareConstexpr(const clang::ASTContext &context, clang::SourceLocation location,
                                clang::SourceLocation end, clang::SourceLocation readMacro)
{
    const clang::SourceManager &sourceManager = context.getSourceManager();
    const auto [fileId, offset] = sourceManager.getDecomposedLoc(location);
    if (end.isValid() && sourceManager.getFileID(end) != fileId)
        return true;

    const llvm::StringRef buffer = sourceManager.getBufferData(fileId);
    clang::Lexer lexer(sourceManager.getLocForStartOfFile(fileId), context.getLangOpts(),
                       buffer.begin(), buffer.begin() + offset, buffer.end());
    clang::Token token;
    for (bool first = true; !lexer.LexFromRawLexer(token); first = false) {
        if (end.isValid() ? !(token.getLocation() < end) : (!first && token.isAtStartOfLine()))
            break;
        if (!token.is(clang::tok::raw_identifier) || token.getLocation() == readMacro)
            continue;
        const llvm::StringRef spelling = token.getRawIdentifier();
        if (spelling == "constexpr" || spelling == "consteval"
            || context.Idents.get(spelling).hasMacroDefinition()) {
            return true;
        }
    }
    return false;
}

/*
  Returns \c true if \a declaration is constexpr as its author declared it.

  Clang treats a function that's explicitly defaulted on its first
  declaration as constexpr whenever the implicit declaration would be,
  and records that the same way as a written specifier. Which functions
  qualify depends on the language standard and the libclang version, so
  for these functions, look for a \c constexpr or \c consteval specifier
  before the name instead. When a macro declares the function, or a macro
  starts the declaration, look in the macro's definition. A macro may
  expand to either specifier, and the preprocessor isn't available here,
  so keep Clang's answer when the source can't be traced like this.
*/
static bool isConstexprAsDeclared(const clang::FunctionDecl *declaration)
{
    if (!declaration->isConstexpr())
        return false;
    if (!declaration->isExplicitlyDefaulted())
        return true;

    const clang::ASTContext &context = declaration->getASTContext();
    const clang::SourceManager &sourceManager = context.getSourceManager();
    clang::SourceLocation begin = declaration->getBeginLoc();
    const clang::SourceLocation name = declaration->getLocation();
    if (name.isMacroID()) {
        begin = macroBodyLocation(sourceManager, begin);
        const clang::SourceLocation nameInBody = macroBodyLocation(sourceManager, name);
        if (sourceManager.getFileID(begin) != sourceManager.getFileID(nameInBody))
            return true;
        return mayDeclareConstexpr(context, sourceManager.getSpellingLoc(begin),
                                   sourceManager.getSpellingLoc(nameInBody), {});
    }

    // Read the definitions of the macros that produce the first tokens,
    // from the innermost expansion outward.
    clang::SourceLocation readMacro;
    while (begin.isMacroID()) {
        if (sourceManager.isMacroArgExpansion(begin))
            return true;
        if (mayDeclareConstexpr(context, sourceManager.getImmediateSpellingLoc(begin), {},
                                readMacro)) {
            return true;
        }
        begin = sourceManager.getImmediateExpansionRange(begin).getBegin();
        readMacro = sourceManager.getImmediateSpellingLoc(begin);
    }
    return mayDeclareConstexpr(context, begin, name, readMacro);
}

void ClangVisitor::processFunction(FunctionNode *fn, CXCursor cursor)
{
    CXCursorKind kind = clang_getCursorKind(cursor);
    CXType funcType = clang_getCursorType(cursor);
    fn->setAccess(fromCX_CXXAccessSpecifier(clang_getCXXAccessSpecifier(cursor)));
    fn->setLocation(fromCXSourceLocation(clang_getCursorLocation(cursor)));
    fn->setStatic(clang_CXXMethod_isStatic(cursor));
    fn->setConst(clang_CXXMethod_isConst(cursor));
    fn->setVirtualness(!clang_CXXMethod_isVirtual(cursor)
                               ? FunctionNode::NonVirtual
                               : clang_CXXMethod_isPureVirtual(cursor)
                                       ? FunctionNode::PureVirtual
                                       : FunctionNode::NormalVirtual);

    // REMARK: We assume that the following operations and casts are
    // generally safe.
    // Callers of those methods will generally check at the LibClang
    // level the kind of cursor we are dealing with and will pass on
    // only valid cursors that are of a function kind and that are at
    // least a declaration.
    //
    // Failure to do so implies a bug in the call chain and should be
    // dealt with as such.
    const clang::Decl* declaration = get_cursor_declaration(cursor);

    assert(declaration);

    const clang::FunctionDecl* function_declaration = declaration->getAsFunction();

    if (kind == CXCursor_Constructor
        // a constructor template is classified as CXCursor_FunctionTemplate
        || (kind == CXCursor_FunctionTemplate && fn->name() == parent_->name()))
        fn->setMetaness(Metaness::Ctor);
    else if (kind == CXCursor_Destructor)
        fn->setMetaness(Metaness::Dtor);
    else if (kind != CXCursor_ConversionFunction)
        fn->setReturnType(QString::fromStdString(get_fully_qualified_type_name(
            function_declaration->getReturnType(),
            function_declaration->getASTContext()
        )));

    const clang::CXXConstructorDecl* constructor_declaration = llvm::dyn_cast<const clang::CXXConstructorDecl>(function_declaration);

    if (constructor_declaration && constructor_declaration->isCopyConstructor()) fn->setMetaness(Metaness::CCtor);
    else if (constructor_declaration && constructor_declaration->isMoveConstructor()) fn->setMetaness(Metaness::MCtor);

    const clang::CXXConversionDecl* conversion_declaration = llvm::dyn_cast<const clang::CXXConversionDecl>(function_declaration);

    if (isConstexprAsDeclared(function_declaration)) fn->markConstexpr();
    if (function_declaration->isExplicitlyDefaulted()) fn->markExplicitlyDefaulted();
    if (function_declaration->isDeletedAsWritten()) fn->markDeletedAsWritten();
    if (
        (constructor_declaration && constructor_declaration->isExplicit()) ||
        (conversion_declaration && conversion_declaration->isExplicit())
    ) fn->markExplicit();

    const clang::CXXMethodDecl* method_declaration = llvm::dyn_cast<const clang::CXXMethodDecl>(function_declaration);

    if (method_declaration && method_declaration->isCopyAssignmentOperator()) fn->setMetaness(Metaness::CAssign);
    else if (method_declaration && method_declaration->isMoveAssignmentOperator()) fn->setMetaness(Metaness::MAssign);

    const clang::FunctionType* function_type = function_declaration->getFunctionType();
    const clang::FunctionProtoType* function_prototype = static_cast<const clang::FunctionProtoType*>(function_type);

    if (function_prototype) {
        clang::FunctionProtoType::ExceptionSpecInfo exception_specification = function_prototype->getExceptionSpecInfo();

        if (exception_specification.Type != clang::ExceptionSpecificationType::EST_None) {
            const std::string exception_specification_spelling =
                exception_specification.NoexceptExpr ? get_expression_as_string(
                    exception_specification.NoexceptExpr,
                    function_declaration->getASTContext()
                ) : "";

            if (exception_specification_spelling != "false")
                fn->markNoexcept(QString::fromStdString(exception_specification_spelling));
        }
    }

    // Collect every concept references a function carries (trailing requires
    // clause, any constrained-auto parameter types).
    // From Clang 21 we get an AssociatedConstraint struct for the trailing
    // clause (upstream commit 49fd0bf35d2e); earlier Clang versions return
    // a bare Expr*.
    QStringList referenced_concepts;
#if LIBCLANG_VERSION_MAJOR >= 21
    if (const auto trailing_requires = function_declaration->getTrailingRequiresClause();
        trailing_requires.ConstraintExpr) {
        QString requires_str = QString::fromStdString(
            get_expression_as_string(trailing_requires.ConstraintExpr,
                                     function_declaration->getASTContext()));
        fn->setTrailingRequiresClause(requires_str.simplified());
        std::vector<std::string> refs;
        collect_concept_references(trailing_requires.ConstraintExpr, refs);
        for (const auto &ref : refs)
            referenced_concepts << QString::fromStdString(ref);
    }
#else
    if (const clang::Expr *trailing_requires = function_declaration->getTrailingRequiresClause()) {
        QString requires_str = QString::fromStdString(
            get_expression_as_string(trailing_requires,
                                     function_declaration->getASTContext()));
        fn->setTrailingRequiresClause(requires_str.simplified());
        std::vector<std::string> refs;
        collect_concept_references(trailing_requires, refs);
        for (const auto &ref : refs)
            referenced_concepts << QString::fromStdString(ref);
    }
#endif

    CXRefQualifierKind refQualKind = clang_Type_getCXXRefQualifier(funcType);
    if (refQualKind == CXRefQualifier_LValue)
        fn->setRef(true);
    else if (refQualKind == CXRefQualifier_RValue)
        fn->setRefRef(true);
    // For virtual functions, determine what it overrides
    // (except for destructor for which we do not want to classify as overridden)
    if (!fn->isNonvirtual() && kind != CXCursor_Destructor)
        setOverridesForFunction(fn, cursor);

    Parameters &parameters = fn->parameters();
    parameters.clear();
    parameters.reserve(function_declaration->getNumParams());

    for (clang::ParmVarDecl* const parameter_declaration : function_declaration->parameters()) {
        clang::QualType parameter_type = parameter_declaration->getOriginalType();

        parameters.append(QString::fromStdString(get_fully_qualified_type_name(
            parameter_type,
            parameter_declaration->getASTContext()
        )));

        if (const clang::QualType lookup_type =
                    parameterLookupType(parameter_declaration).getCanonicalType();
                lookup_type != parameter_type)
            parameters.last().setCanonicalType(QString::fromStdString(get_fully_qualified_type_name(
                lookup_type,
                parameter_declaration->getASTContext()
            )));

        // Constrained-auto parameter form, e.g. \c {void f(Sortable auto x)}.
        if (const clang::AutoType *auto_type = parameter_type->getContainedAutoType()) {
            if (auto_type->isConstrained()) {
                if (const clang::NamedDecl *concept_decl =
                        auto_type->getTypeConstraintConcept()) {
                    referenced_concepts << QString::fromStdString(
                            concept_decl->getQualifiedNameAsString());
                }
            }
        }
    }

    if (!referenced_concepts.isEmpty()) {
        referenced_concepts.sort();
        referenced_concepts.removeDuplicates();
        fn->setReferencedConcepts(std::move(referenced_concepts));
    }

    if (parameters.count() > 0) {
        if (parameters.last().type().endsWith(QLatin1String("QPrivateSignal"))) {
            parameters.pop_back(); // remove the QPrivateSignal argument
            parameters.setPrivateSignal();
        }
    }

    if (clang_isFunctionTypeVariadic(funcType))
        parameters.append(QStringLiteral("..."));
    readParameterNamesAndAttributes(fn, cursor);

    if (declaration && declaration->getFriendObjectKind() != clang::Decl::FOK_None) {
        fn->setRelatedNonmember(true);
        Q_ASSERT(function_declaration);

        const bool hasNamespaceScopeRedeclaration =
                std::any_of(function_declaration->redecls_begin(),
                            function_declaration->redecls_end(),
                            [](const clang::FunctionDecl *r) {
                                return r->getFriendObjectKind() == clang::Decl::FOK_None;
                            });
        if (!hasNamespaceScopeRedeclaration)
            fn->setHiddenFriend(true);
    }

    // Capture before the header TU dies. Do not change the recorded spelling,
    // canonical spelling, or the ordinary declaration deduplication rules.
    const clang::TemplateParameterList *binders = nullptr;
    if (const auto *functionTemplate = function_declaration->getDescribedFunctionTemplate()) {
        binders = functionTemplate->getTemplateParameters();
    } else if (fn->isHiddenFriend()) {
        const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(function_declaration->getLexicalDeclContext());
        if (const auto *classTemplate = record ? record->getDescribedClassTemplate() : nullptr)
            binders = classTemplate->getTemplateParameters();
    }
    if (binders && !fn->trailingRequiresClause()) {
        fn->setTemplateParameterKey(templateParameterKey(*binders));
        QList<QByteArray> typeKeys;
        for (int i = 0; i < parameters.count() && i < int(function_declaration->getNumParams()); ++i)
            typeKeys.append(hiddenFriendTypeKey(parameterLookupType(function_declaration->getParamDecl(i)),
                                               *binders));
        fn->setTemplateParameterTypeKeys(std::move(typeKeys));
    }
}

bool ClangVisitor::parseProperty(const QString &spelling, const Location &loc)
{
    if (!spelling.startsWith(QLatin1String("Q_PROPERTY"))
        && !spelling.startsWith(QLatin1String("QDOC_PROPERTY"))
        && !spelling.startsWith(QLatin1String("Q_OVERRIDE")))
        return false;

    qsizetype lpIdx = spelling.indexOf(QChar('('));
    qsizetype rpIdx = spelling.lastIndexOf(QChar(')'));
    if (lpIdx <= 0 || rpIdx <= lpIdx)
        return false;

    QString signature = spelling.mid(lpIdx + 1, rpIdx - lpIdx - 1);
    signature = signature.simplified();
    QStringList parts = signature.split(QChar(' '), Qt::SkipEmptyParts);

    static const QStringList attrs =
            QStringList() << "READ"     << "MEMBER"     << "WRITE"
                          << "NOTIFY"   << "CONSTANT"   << "FINAL"
                          << "REQUIRED" << "BINDABLE"   << "DESIGNABLE"
                          << "RESET"    << "REVISION"   << "SCRIPTABLE"
                          << "STORED"   << "USER";

    // Find the location of the first attribute. All preceding parts
    // represent the property type + name.
    auto it = std::find_if(parts.cbegin(), parts.cend(),
                           [](const QString &attr) -> bool {
        return attrs.contains(attr);
    });

    if (it == parts.cend() || std::distance(parts.cbegin(), it) < 2)
        return false;

    QStringList typeParts;
    std::copy(parts.cbegin(), it, std::back_inserter(typeParts));
    parts.erase(parts.cbegin(), it);
    QString name = typeParts.takeLast();

    // Move the pointer operator(s) from name to type
    while (!name.isEmpty() && name.front() == QChar('*')) {
        typeParts.last().push_back(name.front());
        name.removeFirst();
    }

    // Need at least READ or MEMBER + getter/member name
    if (parts.size() < 2 || name.isEmpty())
        return false;

    auto *property = new PropertyNode(parent_, name);
    property->setAccess(Access::Public);
    property->setLocation(loc);
    property->setDataType(typeParts.join(QChar(' ')));

    int i = 0;
    while (i < parts.size()) {
        const QString &key = parts.at(i++);
        // Keywords with no associated values
        if (key == "CONSTANT") {
            property->setConstant();
        } else if (key == "REQUIRED") {
            property->setRequired();
        }
        if (i < parts.size()) {
            QString value = parts.at(i++);
            if (key == "READ") {
                qdb_->addPropertyFunction(property, value, PropertyNode::FunctionRole::Getter);
            } else if (key == "WRITE") {
                qdb_->addPropertyFunction(property, value, PropertyNode::FunctionRole::Setter);
                property->setWritable(true);
            } else if (key == "MEMBER") {
                property->setWritable(true);
            } else if (key == "STORED") {
                property->setStored(value.toLower() == "true");
            } else if (key == "BINDABLE") {
                property->setPropertyType(PropertyNode::PropertyType::BindableProperty);
                qdb_->addPropertyFunction(property, value, PropertyNode::FunctionRole::Bindable);
            } else if (key == "RESET") {
                qdb_->addPropertyFunction(property, value, PropertyNode::FunctionRole::Resetter);
            } else if (key == "NOTIFY") {
                qdb_->addPropertyFunction(property, value, PropertyNode::FunctionRole::Notifier);
            }
        }
    }
    return true;
}

/*!
  Given a comment at location \a loc, return a Node for this comment
  \a nextCommentLoc is the location of the next comment so the declaration
  must be inbetween.
  Returns nullptr if no suitable declaration was found between the two comments.
 */
Node *ClangVisitor::nodeForCommentAtLocation(CXSourceLocation loc, CXSourceLocation nextCommentLoc)
{
    ClangVisitor::SimpleLoc docloc;
    clang_getPresumedLocation(loc, nullptr, &docloc.line, &docloc.column);
    auto decl_it = declMap_.upperBound(docloc);
    if (decl_it == declMap_.end())
        return nullptr;

    unsigned int declLine = decl_it.key().line;
    unsigned int nextCommentLine;
    clang_getPresumedLocation(nextCommentLoc, nullptr, &nextCommentLine, nullptr);
    if (nextCommentLine < declLine)
        return nullptr; // there is another comment before the declaration, ignore it.

    // make sure the previous decl was finished.
    if (decl_it != declMap_.begin()) {
        CXSourceLocation prevDeclEnd = clang_getRangeEnd(clang_getCursorExtent(*(std::prev(decl_it))));
        unsigned int prevDeclLine;
        clang_getPresumedLocation(prevDeclEnd, nullptr, &prevDeclLine, nullptr);
        if (prevDeclLine >= docloc.line) {
            // The previous declaration was still going. This is only valid if the previous
            // declaration is a parent of the next declaration.
            auto parent = clang_getCursorLexicalParent(*decl_it);
            if (!clang_equalCursors(parent, *(std::prev(decl_it))))
                return nullptr;
        }
    }
    auto *node = findNodeForCursor(qdb_, *decl_it);
    // borrow the parameter name from the definition
    if (node && node->isFunction(Genus::CPP))
        readParameterNamesAndAttributes(static_cast<FunctionNode *>(node), *decl_it);
    return node;
}

ClangCodeParser::ClangCodeParser(
    QDocDatabase* qdb,
    Config& config,
    const std::vector<QByteArray>& include_paths,
    const QList<QByteArray>& defines,
    std::optional<std::reference_wrapper<const PCHFile>> pch
) : m_qdb{qdb},
    m_includePaths{include_paths},
    m_defines{defines},
    m_pch{pch}
{
    m_allHeaders = config.getHeaderFiles();
    m_internalFilePatterns = config.getInternalFilePatternsCompiled();
}

static const char *defaultArgs_[] = {
    "-std=c++20",
#ifndef Q_OS_WIN
    "-fPIC",
#else
    "-fms-compatibility-version=19",
#endif
    "-DQ_QDOC",
    "-DQ_CLANG_QDOC",
    "-DQT_DISABLE_DEPRECATED_UP_TO=0",
    "-DQT_ANNOTATE_CLASS(type,...)=static_assert(sizeof(#__VA_ARGS__),#type);",
    "-DQT_ANNOTATE_CLASS2(type,a1,a2)=static_assert(sizeof(#a1,#a2),#type);",
    "-DQT_ANNOTATE_FUNCTION(a)=__attribute__((annotate(#a)))",
    "-DQT_ANNOTATE_ACCESS_SPECIFIER(a)=__attribute__((annotate(#a)))",
    "-Wno-constant-logical-operand",
    "-Wno-macro-redefined",
    "-Wno-nullability-completeness",
    "-fvisibility=default",
    "-ferror-limit=0",
    "-xc++"
};

static std::vector<const char *> toConstCharPointers(const std::vector<QByteArray> &args)
{
    std::vector<const char *> pointers;
    pointers.reserve(args.size());
    for (const auto &arg : args)
        pointers.push_back(arg.constData());
    return pointers;
}

/*!
  Load the default arguments and the defines into \a args.
  Clear \a args first.
 */
void getDefaultArgs(const QList<QByteArray>& defines, std::vector<QByteArray>& args)
{
    args.clear();
    for (const char *arg : defaultArgs_)
        args.emplace_back(arg);

    // Add the defines from the qdocconf file.
    for (const auto &p : std::as_const(defines))
        args.push_back(p);
}

/*!
  Load the include paths into \a args.
 */
void getMoreArgs(
    const std::vector<QByteArray>& include_paths,
    std::vector<QByteArray>& args
) {
    if (include_paths.empty()) {
        qCWarning(lcQdoc) << "No include paths provided."
                          << "Set 'includepaths' in the qdocconf file"
                          << "or pass -I flags on the command line."
                          << "C++ parsing may produce incomplete results.";
    } else {
        args.insert(args.end(), include_paths.begin(), include_paths.end());
    }
}

/*!
  Building the PCH must be possible when there are no .cpp
  files, so it is moved here to its own member function, and
  it is called after the list of header files is complete.
 */
std::optional<PCHFile> buildPCH(
    QDocDatabase* qdb,
    QString module_header,
    const std::set<Config::HeaderFilePath>& all_headers,
    const std::vector<QByteArray>& include_paths,
    const QList<QByteArray>& defines,
    const InclusionPolicy& policy
) {
    static std::vector<QByteArray> arguments{};

    if (module_header.isEmpty()) return std::nullopt;

    getDefaultArgs(defines, arguments);
    getMoreArgs(include_paths, arguments);

    flags_ = static_cast<CXTranslationUnit_Flags>(CXTranslationUnit_Incomplete
                                                  | CXTranslationUnit_SkipFunctionBodies
                                                  | CXTranslationUnit_KeepGoing);

    CompilationIndex index{ clang_createIndex(1, kClangDontDisplayDiagnostics) };

    QTemporaryDir pch_directory{QDir::tempPath() + QLatin1String("/qdoc_pch")};
    if (!pch_directory.isValid()) return std::nullopt;

    const QByteArray module = module_header.toUtf8();
    QByteArray header;

    qCDebug(lcQdoc) << "Build and visit PCH for" << module_header;
    // A predicate for std::find_if() to locate a path to the module's header
    // (e.g. QtGui/QtGui) to be used as pre-compiled header
    struct FindPredicate
    {
        enum SearchType { Any, Module };
        QByteArray &candidate_;
        const QByteArray &module_;
        SearchType type_;
        FindPredicate(QByteArray &candidate, const QByteArray &module,
                        SearchType type = Any)
            : candidate_(candidate), module_(module), type_(type)
        {
        }

        bool operator()(const QByteArray &p) const
        {
            if (type_ != Any && !p.endsWith(module_))
                return false;
            candidate_ = p + "/";
            candidate_.append(module_);
            if (p.startsWith("-I"))
                candidate_ = candidate_.mid(2);
            return QFile::exists(QString::fromUtf8(candidate_));
        }
    };

    // First, search for an include path that contains the module name, then any path
    QByteArray candidate;
    auto it = std::find_if(include_paths.begin(), include_paths.end(),
                            FindPredicate(candidate, module, FindPredicate::Module));
    if (it == include_paths.end())
        it = std::find_if(include_paths.begin(), include_paths.end(),
                            FindPredicate(candidate, module, FindPredicate::Any));
    if (it != include_paths.end())
        header = std::move(candidate);

    if (header.isEmpty()) {
        qWarning() << "(qdoc) Could not find the module header in include paths for module"
                    << module << "  (include paths: " << include_paths << ")";
        qWarning() << "       Artificial module header built from header dirs in qdocconf "
                        "file";
    }
    arguments.push_back("-xc++");

    TranslationUnit tu;

    QString tmpHeader = pch_directory.path() + "/" + module;
    if (QFile tmpHeaderFile(tmpHeader); tmpHeaderFile.open(QIODevice::Text | QIODevice::WriteOnly)) {
        QTextStream out(&tmpHeaderFile);
        if (header.isEmpty()) {
            for (const auto& [header_path, header_name] : all_headers) {
                bool shouldInclude = !header_name.startsWith("moc_"_L1);

                // Conditionally include private headers based on showInternal setting
                if (header_name.endsWith("_p.h"_L1))
                    shouldInclude = shouldInclude && policy.showInternal;

                if (shouldInclude) {
                    out << "#include \"" << header_path << "/" << header_name << "\"\n";
                }
            }
        } else {
            QFileInfo headerFile(header);
            if (!headerFile.exists()) {
                qWarning() << "Could not find module header file" << header;
                return std::nullopt;
            }

            out << "#include \"" << header << "\"\n";

            if (policy.showInternal) {
                for (const auto& [header_path, header_name] : all_headers) {
                    bool shouldInclude = !header_name.startsWith("moc_"_L1);
                    if (header_name.endsWith("_p.h"_L1) && shouldInclude)
                        out << "#include \"" << header_path << "/" << header_name << "\"\n";
                }
            }
        }
    }

    const auto argPointers = toConstCharPointers(arguments);
    const QByteArray tmpHeaderLocal = tmpHeader.toLatin1();
    CXErrorCode err =
            clang_parseTranslationUnit2(index, tmpHeaderLocal.constData(), argPointers.data(),
                                        static_cast<int>(argPointers.size()), nullptr, 0,
                                        flags_ | CXTranslationUnit_ForSerialization, &tu.tu);
    qCDebug(lcQdoc) << __FUNCTION__ << "clang_parseTranslationUnit2(" << tmpHeader << arguments
                    << ") returns" << err;

    printDiagnostics(tu);

    if (err || !tu) {
        qCCritical(lcQdoc) << "Could not create PCH file for " << module_header;
        return std::nullopt;
    }

    QByteArray pch_name = pch_directory.path().toUtf8() + "/" + module + ".pch";
    auto error = clang_saveTranslationUnit(tu, pch_name.constData(),
                                            clang_defaultSaveOptions(tu));
    if (error) {
        qCCritical(lcQdoc) << "Could not save PCH file for" << module_header;
        return std::nullopt;
    }

    // Visit the header now, as token from pre-compiled header won't be visited
    // later
    CXCursor cur = clang_getTranslationUnitCursor(tu);
    auto &config = Config::instance();
    ClangVisitor visitor(qdb, all_headers, config.getInternalFilePatternsCompiled());
    visitor.visitChildren(cur);
    qCDebug(lcQdoc) << "PCH built and visited for" << module_header;

    return std::make_optional(PCHFile{std::move(pch_directory), std::move(pch_name)});
}

static float getUnpatchedVersion(QString t)
{
    if (t.count(QChar('.')) > 1)
        t.truncate(t.lastIndexOf(QChar('.')));
    return t.toFloat();
}

/*!
  Get ready to parse the C++ cpp file identified by \a filePath
  and add its parsed contents to the database. \a location is
  used for reporting errors.

  If parsing C++ header file as source, do not use the precompiled
  header as the source file itself is likely already included in the
  PCH and therefore interferes visiting the TU's children.
 */
ParsedCppFileIR ClangCodeParser::parse_cpp_file(const QString &filePath)
{
    flags_ = static_cast<CXTranslationUnit_Flags>(CXTranslationUnit_Incomplete
                                                  | CXTranslationUnit_SkipFunctionBodies
                                                  | CXTranslationUnit_KeepGoing);

    CompilationIndex index{ clang_createIndex(1, kClangDontDisplayDiagnostics) };

    getDefaultArgs(m_defines, m_args);
    if (m_pch && !filePath.endsWith(".mm")
            && !std::holds_alternative<CppHeaderSourceFile>(tag_source_file(filePath).second)) {
        m_args.push_back("-w");
        m_args.push_back("-include-pch");
        m_args.push_back((*m_pch).get().name);
    }
    getMoreArgs(m_includePaths, m_args);

    TranslationUnit tu;
    const auto argPointers = toConstCharPointers(m_args);
    const QByteArray filePathLocal = filePath.toLocal8Bit();
    CXErrorCode err =
            clang_parseTranslationUnit2(index, filePathLocal.constData(), argPointers.data(),
                                        static_cast<int>(argPointers.size()), nullptr, 0, flags_, &tu.tu);
    qCDebug(lcQdoc) << __FUNCTION__ << "clang_parseTranslationUnit2(" << filePath << m_args
                    << ") returns" << err;
    printDiagnostics(tu);

    if (err || !tu) {
        qWarning() << "(qdoc) Could not parse source file" << filePath << " error code:" << err;
        return {};
    }

    ParsedCppFileIR parse_result{};

    CXCursor tuCur = clang_getTranslationUnitCursor(tu);
    ClangVisitor visitor(m_qdb, m_allHeaders, m_internalFilePatterns);
    visitor.visitChildren(tuCur);

    CXToken *tokens;
    unsigned int numTokens = 0;
    const QSet<QString> &commands = CppCodeParser::topic_commands + CppCodeParser::meta_commands;
    clang_tokenize(tu, clang_getCursorExtent(tuCur), &tokens, &numTokens);

    for (unsigned int i = 0; i < numTokens; ++i) {
        if (clang_getTokenKind(tokens[i]) != CXToken_Comment)
            continue;
        QString comment = fromCXString(clang_getTokenSpelling(tu, tokens[i]));
        if (!comment.startsWith("/*!"))
            continue;

        auto commentLoc = clang_getTokenLocation(tu, tokens[i]);
        auto loc = fromCXSourceLocation(commentLoc);
        auto end_loc = fromCXSourceLocation(clang_getRangeEnd(clang_getTokenExtent(tu, tokens[i])));
        Doc::trimCStyleComment(loc, comment);

        // Doc constructor parses the comment.
        Doc doc(loc, end_loc, comment, commands, CppCodeParser::topic_commands);
        if (hasTooManyTopics(doc))
            continue;

        if (doc.topicsUsed().isEmpty()) {
            Node *n = nullptr;
            if (i + 1 < numTokens) {
                // Try to find the next declaration.
                CXSourceLocation nextCommentLoc = commentLoc;
                while (i + 2 < numTokens && clang_getTokenKind(tokens[i + 1]) != CXToken_Comment)
                    ++i; // already skip all the tokens that are not comments
                nextCommentLoc = clang_getTokenLocation(tu, tokens[i + 1]);
                n = visitor.nodeForCommentAtLocation(commentLoc, nextCommentLoc);
            }

            if (n) {
                parse_result.tied.emplace_back(TiedDocumentation{doc, n});
            } else if (CodeParser::isWorthWarningAbout(doc)) {
                bool future = false;
                if (doc.metaCommandsUsed().contains(COMMAND_SINCE)) {
                    QString sinceVersion = doc.metaCommandArgs(COMMAND_SINCE).at(0).first;
                    if (getUnpatchedVersion(std::move(sinceVersion)) >
                        getUnpatchedVersion(Config::instance().get(CONFIG_VERSION).asString()))
                        future = true;
                }
                if (!future) {
                    doc.location().warning(
                            QStringLiteral("Cannot tie this documentation to anything"),
                            QStringLiteral("qdoc found a /*! ... */ comment, but there was no "
                                           "topic command (e.g., '\\%1', '\\%2') in the "
                                           "comment and qdoc could not associate the "
                                           "declaration or definition following the "
                                           "comment with a documented entity.")
                                    .arg(COMMAND_FN, COMMAND_PAGE));
                }
            }
        } else {
            parse_result.untied.emplace_back(UntiedDocumentation{doc, QStringList()});

            CXCursor cur = clang_getCursor(tu, commentLoc);
            while (true) {
                CXCursorKind kind = clang_getCursorKind(cur);
                if (clang_isTranslationUnit(kind) || clang_isInvalid(kind))
                    break;
                if (kind == CXCursor_Namespace) {
                    parse_result.untied.back().context << fromCXString(clang_getCursorSpelling(cur));
                }
                cur = clang_getCursorLexicalParent(cur);
            }
        }
    }

    clang_disposeTokens(tu, tokens, numTokens);
    m_namespaceScope.clear();
    s_fn.clear();

    return parse_result;
}

/*!
  Use clang to parse the function signature from a function
  command. \a location is used for reporting errors. \a fnSignature
  is the string to parse. It is always a function decl.
  \a idTag is the optional bracketed argument passed to \\fn, or
  an empty string.
  \a context is a string list representing the scope (namespaces)
  under which the function is declared.

  Returns a variant that's either a Node instance tied to the
  function declaration, or a parsing failure for later processing.
 */
std::variant<Node*, FnMatchError> FnCommandParser::operator()(const Location &location, const QString &fnSignature,
                                  const QString &idTag, QStringList context)
{
    Node *fnNode = nullptr;
    /*
      If the \fn command begins with a tag, then don't try to
      parse the \fn command with clang. Use the tag to search
      for the correct function node. It is an error if it can
      not be found. Return 0 in that case.
    */
    if (!idTag.isEmpty()) {
        fnNode = m_qdb->findFunctionNodeForTag(idTag);
        if (!fnNode) {
            location.error(
                    QStringLiteral("tag \\fn [%1] not used in any include file in current module").arg(idTag));
        } else {
            /*
              The function node was found. Use the formal
              parameter names from the \fn command, because
              they will be the names used in the documentation.
             */
            auto *fn = static_cast<FunctionNode *>(fnNode);
            QStringList leftParenSplit = fnSignature.mid(fnSignature.indexOf(fn->name())).split('(');
            if (leftParenSplit.size() > 1) {
                QStringList rightParenSplit = leftParenSplit[1].split(')');
                if (!rightParenSplit.empty()) {
                    QString params = rightParenSplit[0];
                    if (!params.isEmpty()) {
                        QStringList commaSplit = params.split(',');
                        Parameters &parameters = fn->parameters();
                        if (parameters.count() == commaSplit.size()) {
                            for (int i = 0; i < parameters.count(); ++i) {
                                QStringList blankSplit = commaSplit[i].split(' ', Qt::SkipEmptyParts);
                                if (blankSplit.size() > 1) {
                                    QString pName = blankSplit.last();
                                    // Remove any non-letters from the start of parameter name
                                    auto it = std::find_if(std::begin(pName), std::end(pName),
                                            [](const QChar &c) { return c.isLetter(); });
                                    parameters[i].setName(
                                            pName.remove(0, std::distance(std::begin(pName), it)));
                                }
                            }
                        }
                    }
                }
            }
        }
        return fnNode;
    }
    auto flags = static_cast<CXTranslationUnit_Flags>(CXTranslationUnit_Incomplete
                                                      | CXTranslationUnit_SkipFunctionBodies
                                                      | CXTranslationUnit_KeepGoing);

    CompilationIndex index{ clang_createIndex(1, kClangDontDisplayDiagnostics) };

    getDefaultArgs(m_defines, m_args);

    if (m_pch) {
        m_args.push_back("-w");
        m_args.push_back("-include-pch");
        m_args.push_back((*m_pch).get().name);
    }

    TranslationUnit tu;
    QByteArray s_fn{};
    for (const auto &ns : std::as_const(context))
        s_fn.prepend("namespace " + ns.toUtf8() + " {");
    s_fn += fnSignature.toUtf8();
    if (!s_fn.endsWith(";"))
        s_fn += "{ }";
    s_fn.append(context.size(), '}');

    const char *dummyFileName = fnDummyFileName;
    CXUnsavedFile unsavedFile { dummyFileName, s_fn.constData(),
                                static_cast<unsigned long>(s_fn.size()) };
    const auto argPointers = toConstCharPointers(m_args);
    CXErrorCode err = clang_parseTranslationUnit2(index, dummyFileName, argPointers.data(),
                                                  int(argPointers.size()), &unsavedFile, 1, flags, &tu.tu);
    qCDebug(lcQdoc) << __FUNCTION__ << "clang_parseTranslationUnit2(" << dummyFileName << m_args
                    << ") returns" << err;
    printDiagnostics(tu);
    if (err || !tu) {
        location.error(QStringLiteral("clang could not parse \\fn %1").arg(fnSignature));
        return fnNode;
    } else {
        /*
          Always visit the tu if one is constructed, because
          it might be possible to find the correct node, even
          if clang detected diagnostics. Only bother to report
          the diagnostics if they stop us finding the node.
         */
        CXCursor cur = clang_getTranslationUnitCursor(tu);
        auto &config = Config::instance();
        ClangVisitor visitor(m_qdb, m_allHeaders, config.getInternalFilePatternsCompiled());
        bool ignoreSignature = false;
        const FnLookupResult fnLookup = visitor.visitFnArg(cur, ignoreSignature);
        if (fnLookup.isAmbiguous())
            return FnMatchError{ fnSignature, location };
        fnNode = fnLookup.node();

        if (!fnNode) {
            unsigned diagnosticCount = clang_getNumDiagnostics(tu);
            const auto &config = Config::instance();
            if (diagnosticCount > 0 && (!config.preparing() || config.singleExec())) {
               return FnMatchError{ fnSignature, location };
            }
        }
    }
    return fnNode;
}

QT_END_NAMESPACE
