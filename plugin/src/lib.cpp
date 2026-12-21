module;
#include <clang/AST/ASTConsumer.h>
#include <clang/AST/Attr.h>
#include <clang/AST/DeclTemplate.h>
#include <clang/AST/ExprCXX.h>
#include <clang/AST/ExprConcepts.h>
#include <clang/AST/Mangle.h>
#include <clang/AST/StmtCXX.h>
#include <clang/Basic/Module.h>
#include <clang/Frontend/CompilerInstance.h>
#include <clang/Sema/Lookup.h>
#include <clang/Sema/Sema.h>
#include <llvm/ADT/SmallPtrSet.h>

module vui.compose.plugin;
import std;
import lito.plugin;
import bindgento.clang;
import vui.compose.metadata;

namespace vui_compose {
constexpr llvm::StringLiteral compose_marker = "vui.compose.v3";
constexpr llvm::StringLiteral content_marker = "vui.compose.content.v2";
constexpr llvm::StringLiteral deferred_marker = "vui.compose.deferred.v2";
constexpr llvm::StringLiteral event_marker = "vui.compose.event.v1";
constexpr llvm::StringLiteral remount_marker = "vui.compose.remount.v1";
constexpr llvm::StringLiteral remount_data_marker = "vui.compose.remount.data.v1";
constexpr llvm::StringLiteral remount_type = "vui.compose.remount.type.v1";
constexpr llvm::StringLiteral declaration_marker = "vui.compose.declaration.v1";
constexpr llvm::StringLiteral synchronous_marker = "vui.compose.synchronous.v1";
constexpr llvm::StringLiteral hook_marker = "vui.compose.hook.v2";
constexpr llvm::StringLiteral named_call_marker = "vui.compose.named-call.v1";
constexpr llvm::StringLiteral call_marker = "vui.compose.call.v5";
constexpr llvm::StringLiteral invoke_marker = "vui.compose.invoke.v4";
constexpr llvm::StringLiteral memo_action_marker = "vui.compose.memo-action.v1";

auto annotation(const clang::Decl &declaration, llvm::StringRef name) -> const clang::AnnotateAttr * {
    for (const auto *attribute : declaration.specific_attrs<clang::AnnotateAttr>())
        if (attribute->getAnnotation() == name)
            return attribute;
    return nullptr;
}
auto marked(const clang::FunctionDecl &function, llvm::StringRef name) -> const clang::AnnotateAttr * {
    for (const auto *declaration : function.redecls())
        if (auto *attribute = annotation(*declaration, name))
            return attribute;
    if (auto *pattern = function.getTemplateInstantiationPattern())
        if (pattern != &function)
            return marked(*pattern, name);
    return nullptr;
}
auto parameter_redecl_annotation(const clang::FunctionDecl &function, unsigned index, llvm::StringRef marker) -> bool {
    for (const auto *declaration : function.redecls())
        if (index < declaration->getNumParams() && annotation(*declaration->getParamDecl(index), marker))
            return true;
    return false;
}
auto parameter_annotation(const clang::FunctionDecl &function, unsigned index, llvm::StringRef marker) -> bool {
    if (parameter_redecl_annotation(function, index, marker))
        return true;
    if (auto *pattern = function.getTemplateInstantiationPattern())
        if (pattern != &function)
            return parameter_annotation(*pattern, index, marker);
    return false;
}
auto content_parameter(const clang::FunctionDecl &function, unsigned index) -> bool {
    return parameter_annotation(function, index, content_marker);
}
auto type_marker(clang::QualType type, llvm::StringRef marker) -> bool {
    if (type.isNull())
        return false;
    auto *record = type.getCanonicalType()->getAsCXXRecordDecl();
    if (record)
        for (auto *declaration : record->redecls())
            if (annotation(*declaration, marker))
                return true;
    if (auto *specialization = llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(record))
        return annotation(*specialization->getSpecializedTemplate()->getTemplatedDecl(), marker);
    return false;
}
auto explicit_compose_context(const clang::FunctionDecl &function) -> bool {
    if (!function.getNumParams())
        return false;
    auto type = function.getParamDecl(0)->getType();
    return type->isLValueReferenceType() &&
           type_marker(type.getNonReferenceType(), "vui.compose.context.v2");
}
auto element_result(clang::QualType type) -> bool { return type_marker(type, "vui.compose.element.v1"); }

auto record_name(clang::QualType type) -> std::string {
    auto *record = type->getAsCXXRecordDecl();
    return record ? record->getQualifiedNameAsString() : std::string {};
}

auto action_result(clang::QualType type) -> bool {
    if (type->isVoidType())
        return true;
    auto *result = llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(type->getAsCXXRecordDecl());
    if (!result || result->getQualifiedNameAsString() != "rstd::result::Result")
        return false;
    auto values = result->getTemplateArgs().asArray();
    return values.size() == 2 && record_name(values[0].getAsType()) == "rstd::empty" &&
           record_name(values[1].getAsType()) == "vui::compose::ComposeError";
}

auto component_field(const clang::FieldDecl &field, bindgento::frontend::Collector &collector) -> vui::metadata::Field {
    const auto type = field.getType().getCanonicalType();
    vui::metadata::Field result { field.getNameAsString(), collector.type(field.getType()), field.hasInClassInitializer() };
    auto *spec = llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(type->getAsCXXRecordDecl());
    if (!spec || type.hasQualifiers())
        return result;
    auto args = spec->getTemplateArgs().asArray();
    if (args.size() != 1)
        return result;
    const auto name = spec->getSpecializedTemplate()->getQualifiedNameAsString();
    if ((name == "vui::compose::ContentFor" || name == "vui::compose::OptionalContentFor") &&
        args[0].getKind() == clang::TemplateArgument::Pack) {
        result.role = vui::metadata::Role::Content;
        result.optional_callback = name == "vui::compose::OptionalContentFor";
        for (const auto &arg : args[0].pack_elements())
            result.parameters.push_back(collector.type(arg.getAsType()));
    } else if ((name == "vui::compose::Action" || name == "vui::compose::OptionalAction") &&
               args[0].getKind() == clang::TemplateArgument::Type) {
        auto *signature = args[0].getAsType()->getAs<clang::FunctionProtoType>();
        if (signature && !signature->isVariadic() && action_result(signature->getReturnType())) {
            result.role = vui::metadata::Role::Action;
            result.optional_callback = name == "vui::compose::OptionalAction";
            for (auto parameter : signature->param_types())
                result.parameters.push_back(collector.type(parameter));
        }
    }
    return result;
}

auto component(const clang::FunctionDecl &function, bindgento::frontend::Collector &collector)
    -> vui::metadata::Component {
    vui::metadata::Component decl;
    if (!element_result(function.getReturnType()) || function.getNumParams() != 1)
        return decl;
    auto type = function.getParamDecl(0)->getType().getNonReferenceType();
    auto *record = type->getAsCXXRecordDecl();
    auto *props = record ? record->getDefinition() : nullptr;
    if (!props || !lito::plugin::is_field_aggregate(*props) || !props->getIdentifier() ||
        llvm::isa<clang::ClassTemplateSpecializationDecl>(props))
        return decl;
    decl.props = props->getQualifiedNameAsString();
    for (const auto *field : props->fields())
        decl.fields.push_back(component_field(*field, collector));
    return decl;
}

auto wrapper_payloads(const clang::ClassTemplateDecl &declaration) -> unsigned {
    auto name = declaration.getQualifiedNameAsString();
    if (name == "rstd::result::Result" || name == "std::pair" || name == "std::tuple" ||
        name == "std::variant")
        return 2;
    return name == "rstd::option::Option" || name == "rstd::array_::Array" || name == "vui::state::ValueSnapshot" ||
           name == "alloc::rc::Rc" || name == "alloc::rc::Weak" ||
           name == "alloc::sync::Arc" || name == "alloc::sync::Weak" ||
           name == "alloc::boxed::Box" || name == "alloc::vec::Vec" ||
           name == "std::optional" || name == "std::array" || name == "std::vector" ||
           name == "std::unique_ptr" || name == "std::shared_ptr" || name == "std::weak_ptr";
}

auto mount_bound_type(clang::ASTContext &context, clang::QualType type,
                      llvm::SmallPtrSetImpl<const clang::Type *> &seen) -> bool {
    if (type.isNull() || type->isDependentType())
        return false;
    type = type.getCanonicalType().getNonReferenceType().getUnqualifiedType();
    if (!seen.insert(type.getTypePtr()).second)
        return false;
    if (type->isPointerType())
        return mount_bound_type(context, type->getPointeeType(), seen);
    if (auto *array = context.getAsArrayType(type))
        return mount_bound_type(context, array->getElementType(), seen);
    auto *record = type->getAsCXXRecordDecl();
    if (!record || type_marker(type, remount_type))
        return false;
    if (element_result(type) || type_marker(type, "vui.compose.mount-bound.v1") ||
        type_marker(type, "vui.compose.content.type.v2"))
        return true;
    if (auto *specialization = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record)) {
        auto args = specialization->getTemplateArgs().asArray();
        auto inspect = [&](auto &&self, const clang::TemplateArgument &argument) -> bool {
            if (argument.getKind() == clang::TemplateArgument::Type)
                return mount_bound_type(context, argument.getAsType(), seen);
            if (argument.getKind() == clang::TemplateArgument::Pack)
                for (const auto &item : argument.pack_elements())
                    if (self(self, item))
                        return true;
            return false;
        };
        if (auto payloads = wrapper_payloads(*specialization->getSpecializedTemplate()))
            for (const auto &arg : args.take_front(std::min<size_t>(payloads, args.size())))
                if (inspect(inspect, arg))
                    return true;
    }
    if (auto *definition = record->getDefinition()) {
        for (const auto &base : definition->bases())
            if (mount_bound_type(context, base.getType(), seen))
                return true;
        if (definition->isAggregate() || definition->isLambda())
            for (const auto *field : definition->fields())
                if (mount_bound_type(context, field->getType(), seen))
                    return true;
    }
    return false;
}

auto forwarded_value(const clang::Expr *expr) -> const clang::Expr * {
    if (!expr)
        return nullptr;
    expr = expr->IgnoreParenImpCasts();
    if (const auto *temporary = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expr))
        return temporary->getSubExpr();
    if (const auto *temporary = llvm::dyn_cast<clang::CXXBindTemporaryExpr>(expr))
        return temporary->getSubExpr();
    if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(expr))
        return cleanups->getSubExpr();
    if (const auto *copy = llvm::dyn_cast<clang::CXXConstructExpr>(expr);
        copy && copy->getNumArgs() == 1 && copy->getConstructor()->isCopyOrMoveConstructor())
        return copy->getArg(0);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(expr); call && call->getNumArgs() == 1)
        if (const auto *callee = call->getDirectCallee(); callee && callee->getIdentifier() &&
                                                          (callee->getName() == "move" || callee->getName() == "forward")) {
            auto name = callee->getQualifiedNameAsString();
            if (name == "rstd::move" || name == "rstd::forward" || name == "std::move" || name == "std::forward")
                return call->getArg(0);
        }
    return expr;
}

void diagnose(clang::CompilerInstance &compiler, clang::SourceLocation location, llvm::StringRef message) {
    auto id = compiler.getDiagnostics().getCustomDiagID(clang::DiagnosticsEngine::Error, "%0");
    compiler.getDiagnostics().Report(location, id) << message;
}
auto hash(llvm::StringRef text, std::uint64_t value = 14695981039346656037ull) -> std::uint64_t {
    for (unsigned char byte : text)
        value = (value ^ byte) * 1099511628211ull;
    return value ? value : 1;
}

class Consumer final : public clang::ASTConsumer {
    clang::CompilerInstance &compiler_;
    std::string output_;
    std::set<const clang::FunctionDecl *> processed_;
    std::set<const clang::FunctionDecl *> rejected_;
    std::set<std::pair<clang::SourceLocation, clang::SourceLocation>> warned_captures_;
    std::set<clang::SourceLocation> remount_diagnostics_;
    clang::TemplateDecl *call_ {};
    clang::TemplateDecl *invoke_ {};
    clang::FunctionTemplateDecl *memo_action_input_ {};
    clang::FunctionDecl *source_ {};
    clang::FunctionDecl *named_source_ {};
    bool looked_up_named_source_ {};
    struct Region {
        std::uint64_t identity;
        unsigned next {};
        bool allow_element {}, context {};
    };
    std::map<const clang::FunctionDecl *, Region> synchronous_regions_;
    enum class LambdaRole { Ordinary,
                            Content,
                            Synchronous,
                            Declaration };
    auto synchronous_region(const clang::FunctionDecl &function) const -> const Region * {
        auto found = synchronous_regions_.find(function.getCanonicalDecl());
        if (found != synchronous_regions_.end())
            return &found->second;
        auto *pattern = function.getTemplateInstantiationPattern();
        if (pattern && pattern != &function)
            return synchronous_region(*pattern);
        return nullptr;
    }
    auto runtime_owner(const clang::FunctionDecl &function) -> bool {
        for (auto *owner = function.getDeclContext(); owner; owner = owner->getParent())
            if (auto *space = llvm::dyn_cast<clang::NamespaceDecl>(owner))
                for (auto *declaration : space->redecls())
                    if (annotation(*declaration, "vui.compose.runtime.v1"))
                        return true;
        return false;
    }
    auto compatible(const clang::FunctionDecl &function) -> bool {
        for (auto *declaration : function.redecls()) {
            for (auto *attribute : declaration->specific_attrs<clang::AnnotateAttr>()) {
                auto value = attribute->getAnnotation();
                if (value.starts_with("vui.compose.v") && value != compose_marker) {
                    diagnose(compiler_, declaration->getLocation(), "incompatible compose declaration protocol; rebuild its producer with this plugin");
                    return false;
                }
            }
            for (auto *parameter : declaration->parameters())
                for (auto *attribute : parameter->specific_attrs<clang::AnnotateAttr>()) {
                    auto value = attribute->getAnnotation();
                    if (value.starts_with("vui.compose.content.v") && value != content_marker) {
                        diagnose(compiler_, parameter->getLocation(), "incompatible compose content protocol; rebuild its producer with this plugin");
                        return false;
                    }
                    if (value.starts_with("vui.compose.deferred.v") && value != deferred_marker) {
                        diagnose(compiler_, parameter->getLocation(), "incompatible deferred callback protocol; rebuild its producer with this plugin");
                        return false;
                    }
                    if (value.starts_with("vui.compose.declaration.v") && value != declaration_marker) {
                        diagnose(compiler_, parameter->getLocation(), "incompatible declaration callback protocol; rebuild its producer with this plugin");
                        return false;
                    }
                    if (value.starts_with("vui.compose.synchronous.v") && value != synchronous_marker) {
                        diagnose(compiler_, parameter->getLocation(), "incompatible synchronous callback protocol; rebuild its producer with this plugin");
                        return false;
                    }
                }
        }
        if (auto *pattern = function.getTemplateInstantiationPattern(); pattern && pattern != &function)
            return compatible(*pattern);
        return true;
    }
    void mark_content_body(clang::FunctionDecl &function) {
        // Content slots may supply a context reference themselves, outside the replayed arguments.
        function.addAttr(clang::AnnotateAttr::CreateImplicit(
            compiler_.getASTContext(),
            compose_marker,
            nullptr,
            0,
            function.getSourceRange()));
    }
    auto valid_signature(const clang::FunctionDecl &function) -> bool {
        auto result = function.getReturnType();
        if (result->isDependentType() || result->isUndeducedType())
            return true;
        auto reject = [&](clang::SourceLocation location, llvm::StringRef message) {
            if (rejected_.insert(function.getCanonicalDecl()).second)
                diagnose(compiler_, location, message);
            return false;
        };
        if (result->isReferenceType())
            return reject(function.getLocation(), "vui::compose cannot return a reference");
        if (result->isVoidType() || element_result(result))
            for (const auto *parameter : function.parameters()) {
                auto type = parameter->getType();
                if (type->isDependentType())
                    continue;
                if (type->isRValueReferenceType() ||
                    (type->isLValueReferenceType() && !type.getNonReferenceType().isConstQualified()))
                    return reject(parameter->getLocation(), "vui::compose parameters must be replayable values or const references");
            }
        return true;
    }
    auto intrinsic(llvm::StringRef name, llvm::StringRef marker) -> clang::NamedDecl * {
        auto &sema = compiler_.getSema();
        clang::DeclContext *owner = compiler_.getASTContext().getTranslationUnitDecl();
        for (auto part : { llvm::StringRef("vui"), llvm::StringRef("compose"), llvm::StringRef("compiler") }) {
            clang::LookupResult lookup(sema, &sema.Context.Idents.get(part), {}, clang::Sema::LookupOrdinaryName);
            if (!sema.LookupQualifiedName(lookup, owner) || !lookup.isSingleResult())
                return nullptr;
            owner = llvm::dyn_cast<clang::NamespaceDecl>(lookup.getFoundDecl()->getUnderlyingDecl());
            if (!owner)
                return nullptr;
        }
        clang::LookupResult lookup(sema, &sema.Context.Idents.get(name), {}, clang::Sema::LookupOrdinaryName);
        if (!sema.LookupQualifiedName(lookup, owner))
            return nullptr;
        for (auto *named : lookup) {
            if (auto *function = llvm::dyn_cast<clang::FunctionTemplateDecl>(named->getUnderlyingDecl())) {
                if (marked(*function->getTemplatedDecl(), marker))
                    return function;
            } else if (auto *variable = llvm::dyn_cast<clang::VarTemplateDecl>(named->getUnderlyingDecl())) {
                if (annotation(*variable->getTemplatedDecl(), marker))
                    return variable;
            } else if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(named->getUnderlyingDecl())) {
                if (marked(*function, marker))
                    return function;
            }
        }
        return nullptr;
    }
    auto bridge(llvm::StringRef name, llvm::StringRef marker) -> clang::FunctionTemplateDecl * {
        return llvm::dyn_cast_or_null<clang::FunctionTemplateDecl>(intrinsic(name, marker));
    }
    auto integer(std::uint64_t value, clang::QualType type, clang::SourceLocation location) -> clang::Expr * {
        auto &context = compiler_.getASTContext();
        return clang::IntegerLiteral::Create(context, llvm::APInt(context.getTypeSize(type), value), type, location);
    }
    auto site(Region &region) -> std::uint64_t { return hash(std::to_string(++region.next), region.identity); }
    auto call_site(Region &region, clang::SourceLocation location, llvm::StringRef name = {}) -> clang::Expr * {
        clang::FunctionDecl *helper = nullptr;
        if (!name.empty()) {
            if (!looked_up_named_source_) {
                named_source_ = llvm::dyn_cast_or_null<clang::FunctionDecl>(
                    intrinsic("named_source", "vui.compose.named-source.v1"));
                looked_up_named_source_ = true;
            }
            helper = named_source_;
        }
        if (!helper) {
            if (!source_)
                source_ = llvm::dyn_cast_or_null<clang::FunctionDecl>(intrinsic("source", "vui.compose.source.v2"));
            helper = source_;
        }
        if (!helper) {
            diagnose(compiler_, location, "compose requires the compatible CallSite source bridge; import vui.compose");
            return nullptr;
        }
        auto &sema = compiler_.getSema();
        auto &context = sema.Context;
        auto origin = compiler_.getSourceManager().getPresumedLoc(location);
        auto literal = [&](llvm::StringRef text) -> clang::Expr * {
            auto type = context.getConstantArrayType(context.CharTy.withConst(), llvm::APInt(64, text.size() + 1), nullptr, clang::ArraySizeModifier::Normal, 0);
            return clang::StringLiteral::Create(context, text, clang::StringLiteralKind::Ordinary, false, type, { location });
        };
        auto *reference =
            new (context) clang::DeclRefExpr(context, helper, false, helper->getType(), clang::VK_LValue, location);
        llvm::SmallVector<clang::Expr *> arguments {
            integer(site(region), helper->getParamDecl(0)->getType(), location),
            literal(origin.isValid() ? origin.getFilename() : ""),
            literal(sema.CurContext->isFunctionOrMethod()
                        ? clang::Decl::castFromDeclContext(sema.CurContext)->getDeclKindName()
                        : "compose"),
            integer(origin.isValid() ? origin.getLine() : 0, context.UnsignedIntTy, location),
            integer(origin.isValid() ? origin.getColumn() : 0, context.UnsignedIntTy, location)
        };
        if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(clang::Decl::castFromDeclContext(sema.CurContext)))
            arguments[2] = literal(function->getQualifiedNameAsString());
        if (helper == named_source_)
            arguments.push_back(literal(name));
        auto result = sema.BuildCallExpr(nullptr, reference, location, arguments, location);
        if (result.isInvalid())
            return nullptr;
        clang::Expr::EvalResult value;
        if (!result.get()->EvaluateAsRValue(value, context) || value.HasSideEffects) {
            diagnose(compiler_, location, "compose CallSite must be a compile-time constant");
            return nullptr;
        }
        return clang::ConstantExpr::Create(context, result.get(), value.Val);
    }
    auto callable_name(const clang::CallExpr &call, llvm::StringRef fallback) -> std::string {
        const clang::Expr *object = nullptr;
        if (auto *operation = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&call); operation && operation->getNumArgs())
            object = operation->getArg(0);
        else if (auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call))
            object = member->getImplicitObjectArgument();
        if (object) {
            const clang::NamedDecl *binding = nullptr;
            object = object->IgnoreParenImpCasts();
            if (auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(object))
                binding = reference->getDecl();
            else if (auto *member = llvm::dyn_cast<clang::MemberExpr>(object))
                binding = member->getMemberDecl();
            if (binding && binding->getIdentifier())
                return (fallback + ": " + binding->getName()).str();
        }
        return fallback.str();
    }
    auto lambda(clang::Expr *expression) -> clang::LambdaExpr * {
        expression = expression->IgnoreParenImpCasts();
        if (auto *value = llvm::dyn_cast<clang::LambdaExpr>(expression))
            return value;
        if (auto *value = llvm::dyn_cast<clang::ExprWithCleanups>(expression))
            return lambda(value->getSubExpr());
        if (auto *value = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression))
            return lambda(value->getSubExpr());
        if (auto *value = llvm::dyn_cast<clang::CXXBindTemporaryExpr>(expression))
            return lambda(value->getSubExpr());
        if (auto *value = llvm::dyn_cast<clang::CXXConstructExpr>(expression); value && value->getNumArgs() == 1)
            return lambda(value->getArg(0));
        return nullptr;
    }
    auto retained_lambda(const clang::Expr *argument, bool follow_nonconst = false, unsigned depth = 0)
        -> const clang::LambdaExpr * {
        if (!argument || depth >= 8)
            return nullptr;
        auto *type = argument->getType()->getAsCXXRecordDecl();
        if (!type || !type->isLambda())
            return nullptr;
        if (auto *expression = llvm::dyn_cast<clang::LambdaExpr>(argument))
            return expression;
        auto *value = forwarded_value(argument);
        if (value != argument)
            return retained_lambda(value, follow_nonconst, depth + 1);
        auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(value);
        auto *variable = reference ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl()) : nullptr;
        if (!variable || (!follow_nonconst && !variable->getType().isConstQualified()) || variable->getType()->isReferenceType() ||
            !variable->hasLocalStorage() || variable->getDeclContext() != compiler_.getSema().CurContext)
            return nullptr;
        return retained_lambda(variable->getInit(), follow_nonconst, depth + 1);
    }
    auto referenced_variable(const clang::Expr *value) -> const clang::VarDecl * {
        auto *reference = value ? llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenImpCasts()) : nullptr;
        return reference ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl()) : nullptr;
    }
    auto automatic_referent(const clang::VarDecl *local) -> const clang::VarDecl * {
        for (unsigned depth = 0; local && depth < 8; ++depth) {
            if (!local->hasLocalStorage())
                return nullptr;
            auto *context = compiler_.getSema().CurContext;
            while (context != local->getDeclContext()) {
                auto *function = llvm::dyn_cast_or_null<clang::FunctionDecl>(context);
                if (!function || !synchronous_region(*function))
                    return nullptr;
                context = function->getParentFunctionOrMethod();
            }
            if (!local->getType()->isReferenceType())
                return local;
            local = referenced_variable(local->getInit());
        }
        return nullptr;
    }
    void warn_retained_capture(clang::Expr &argument, bool follow_nonconst = false) {
        auto *expression = retained_lambda(&argument, follow_nonconst);
        if (!expression)
            return;
        auto &diagnostics = compiler_.getDiagnostics();
        auto id = diagnostics.getCustomDiagID(
            clang::DiagnosticsEngine::Warning,
            "retained Vui lambda captures automatic local %0 by reference and may outlive it");
        auto start = expression->getIntroducerRange().getBegin();
        auto initializer = expression->capture_init_begin();
        for (const auto &capture : expression->captures()) {
            auto *init = *initializer++;
            if (capture.getCaptureKind() != clang::LCK_ByRef || !capture.capturesVariable())
                continue;
            const auto *variable = llvm::dyn_cast<clang::VarDecl>(capture.getCapturedVar());
            if (variable && variable->isInitCapture())
                variable = referenced_variable(init);
            auto *local = automatic_referent(variable);
            if (!local)
                continue;
            auto location = capture.getLocation();
            if (start.isValid() && location.isValid() && warned_captures_.emplace(start, location).second)
                diagnostics.Report(location, id) << local;
        }
    }
    auto mount_bound(clang::QualType type) const -> bool {
        llvm::SmallPtrSet<const clang::Type *, 16> seen;
        return mount_bound_type(compiler_.getASTContext(), type, seen);
    }
    void check_remount_returns(const clang::Stmt *statement) {
        if (!statement || llvm::isa<clang::LambdaExpr>(statement))
            return;
        if (auto *returned = llvm::dyn_cast<clang::ReturnStmt>(statement)) {
            auto *value = returned->getRetValue();
            while (value) {
                const auto *source = forwarded_value(value);
                if (source == value)
                    break;
                value = source;
            }
            if (!value || !mount_bound(value->getType()))
                return;
            for (auto *member = llvm::dyn_cast<clang::MemberExpr>(value); member;
                 member = llvm::dyn_cast<clang::MemberExpr>(value))
                value = member->getBase()->IgnoreParenImpCasts();
            auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(value);
            auto *variable = reference ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl()) : nullptr;
            if (((variable && variable->hasGlobalStorage()) || llvm::isa<clang::CXXThisExpr>(value)) &&
                remount_diagnostics_.insert(returned->getReturnLoc()).second)
                diagnose(compiler_, returned->getReturnLoc(), "remount content reuses an external UI value; build it inside the remount factory");
            return;
        }
        for (auto *child : statement->children())
            check_remount_returns(child);
    }
    void check_remount(clang::Expr &argument) {
        if (argument.isTypeDependent() || argument.isValueDependent() ||
            type_marker(argument.getType().getNonReferenceType(), remount_type))
            return;
        auto *expression = retained_lambda(&argument, true);
        if (!expression) {
            if (remount_diagnostics_.insert(argument.getExprLoc()).second)
                diagnose(compiler_, argument.getExprLoc(), "remount content requires a visible lambda or a checked RemountContentFor factory");
            return;
        }
        for (const auto &capture : expression->captures()) {
            if (!capture.capturesVariable())
                continue;
            const auto *variable = capture.getCapturedVar();
            if (!mount_bound(variable->getType()) || !remount_diagnostics_.insert(capture.getLocation()).second)
                continue;
            auto &diagnostics = compiler_.getDiagnostics();
            auto error = diagnostics.getCustomDiagID(clang::DiagnosticsEngine::Error,
                                                     "remount content captures %0 with an existing UI value of type %1; build it inside the remount factory");
            diagnostics.Report(capture.getLocation(), error) << variable << variable->getType();
            if (!variable->isInitCapture()) {
                auto note = diagnostics.getCustomDiagID(clang::DiagnosticsEngine::Note, "captured value declared here");
                diagnostics.Report(variable->getLocation(), note);
            }
        }
        check_remount_returns(expression->getBody());
    }
    void memoize_action(clang::CallExpr &call, Region &region) {
        if (!region.context || call.getNumArgs() != 2 || !llvm::isa<clang::CXXDefaultArgExpr>(call.getArg(1)))
            return;
        auto *expression = lambda(call.getArg(0));
        if (!expression ||
            !clang::ASTContext::hasSameUnqualifiedType(call.getArg(0)->getType(), expression->getType()) ||
            expression->isMutable() || expression->isGenericLambda() ||
            expression->getCaptureDefault() != clang::LCD_None)
            return;

        auto &sema = compiler_.getSema();
        llvm::SmallVector<clang::Expr *> arguments { nullptr };
        auto initializer = expression->capture_init_begin();
        for (const auto &capture : expression->captures()) {
            auto *init = *initializer++;
            if (capture.getCaptureKind() != clang::LCK_ByCopy || !capture.capturesVariable() || capture.isImplicit() ||
                capture.isPackExpansion() || !init)
                return;
            auto *variable = llvm::dyn_cast<clang::VarDecl>(capture.getCapturedVar());
            if (!variable || variable->isInitCapture())
                return;
            const auto type = variable->getType();
            if (type.isVolatileQualified() || !(type->isIntegerType() || type->isEnumeralType()) ||
                sema.Context.getTypeSize(type) > 64 || referenced_variable(init) != variable ||
                init->HasSideEffects(sema.Context))
                return;
            arguments.push_back(init);
        }

        if (!memo_action_input_)
            memo_action_input_ = bridge("memo_action_input", "vui.compose.memo-action-input.v1");
        if (!memo_action_input_)
            return;
        const auto location = call.getExprLoc();
        clang::LookupResult lookup(sema, memo_action_input_->getDeclName(), location, clang::Sema::LookupOrdinaryName);
        lookup.addDecl(memo_action_input_);
        lookup.resolveKind();
        clang::CXXScopeSpec scope;
        auto reference = sema.BuildTemplateIdExpr(scope, {}, lookup, false, nullptr);
        if (reference.isInvalid())
            return;
        arguments[0] = call_site(region, location);
        if (!arguments[0])
            return;
        auto key = sema.BuildCallExpr(nullptr, reference.get(), location, arguments, call.getRParenLoc());
        if (!key.isInvalid() && sema.Context.hasSameType(key.get()->getType(), call.getArg(1)->getType()))
            call.setArg(1, key.get());
    }
    void lambda_body(clang::LambdaExpr &expression, Region &parent, LambdaRole role) {
        auto *function = expression.getCallOperator();
        bool content = role == LambdaRole::Content;
        auto *compose = marked(*function, compose_marker);
        if (content && !compose)
            mark_content_body(*function);
        if (compose && !compose->isImplicit() && !valid_signature(*function))
            return;
        bool composed = content || compose || explicit_compose_context(*function);
        Region nested { site(parent), 0, composed, composed };
        if (role == LambdaRole::Synchronous || role == LambdaRole::Declaration) {
            // Both run inline, but a declaration only registers factories for later composition.
            nested.allow_element = role == LambdaRole::Synchronous && parent.allow_element;
            nested.context = role == LambdaRole::Synchronous && parent.context;
            synchronous_regions_.try_emplace(function->getCanonicalDecl(), nested);
        }
        if (!function->isDependentContext() && processed_.insert(function).second) {
            clang::Sema::ContextRAII scope(compiler_.getSema(), function);
            function->setBody(transform(function->getBody(), nested));
        }
        if (auto *pattern = function->getDescribedFunctionTemplate())
            for (auto *specialization : pattern->specializations())
                process(*specialization);
    }
    void parameter_lambda(clang::Expr *argument, const clang::FunctionDecl &callee, unsigned index, Region &region) {
        if (parameter_annotation(callee, index, event_marker)) {
            if (auto *expression = retained_lambda(argument, true)) {
                auto *function = expression->getCallOperator();
                if (marked(*function, compose_marker) || explicit_compose_context(*function))
                    diagnose(compiler_, argument->getExprLoc(), "event callbacks cannot be compose functions");
            }
        } else if (content_parameter(callee, index)) {
            if (auto *expression = lambda(argument))
                lambda_body(*expression, region, LambdaRole::Content);
        } else if (parameter_annotation(callee, index, declaration_marker)) {
            if (auto *expression = lambda(argument)) {
                if (marked(*expression->getCallOperator(), compose_marker))
                    diagnose(compiler_, argument->getExprLoc(), "lazy declarations cannot be compose functions");
                lambda_body(*expression, region, LambdaRole::Declaration);
            }
        } else if (parameter_annotation(callee, index, synchronous_marker)) {
            if (auto *expression = lambda(argument))
                lambda_body(*expression, region, LambdaRole::Synchronous);
        }
    }
    auto lower(clang::CallExpr &original, clang::FunctionDecl &function, Region &region) -> clang::Expr * {
        auto location = original.getExprLoc();
        if (!valid_signature(function))
            return &original;
        const bool element = element_result(function.getReturnType());
        if (!element && !region.context) {
            diagnose(compiler_, location, "value and void compose calls require an active composition context");
            return &original;
        }
        if (element && !region.allow_element) {
            diagnose(compiler_, location, "compose call in an ordinary lambda requires a content parameter or [[vui::compose]]");
            return &original;
        }
        auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
        bool closure = method && method->getParent()->isLambda();
        if (method && !method->isStatic() && !closure) {
            diagnose(compiler_, location, "compose methods require a static function or a lambda");
            return &original;
        }
        if (!closure && original.getCallee()->HasSideEffects(compiler_.getASTContext())) {
            diagnose(compiler_, location, "compose calls require a callee expression without side effects; use a qualified function name");
            return &original;
        }
        if (closure) {
            auto *operation = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&original);
            if (operation && operation->getNumArgs() > 1 &&
                operation->getArg(0)->HasSideEffects(compiler_.getASTContext())) {
                diagnose(compiler_, location, "evaluate the compose callable before its arguments to preserve C++ evaluation order");
                return &original;
            }
        }
        if (element || function.getReturnType()->isVoidType())
            for (auto *argument : original.arguments())
                warn_retained_capture(*argument, true);
        auto *&helper = closure ? invoke_ : call_;
        if (!helper && !closure)
            helper = llvm::dyn_cast_or_null<clang::VarTemplateDecl>(intrinsic("named_call", named_call_marker));
        if (!helper)
            helper = bridge(closure ? "invoke" : "call", closure ? invoke_marker : call_marker);
        if (!helper) {
            diagnose(compiler_, location, "compose call requires the compatible vui.compose compiler bridge; import vui.compose");
            return &original;
        }
        auto &sema = compiler_.getSema();
        auto &context = sema.Context;
        auto *entry = llvm::dyn_cast<clang::VarTemplateDecl>(helper);
        clang::TemplateArgumentListInfo templates(location, location);
        if (!closure) {
            auto *reference = new (context)
                clang::DeclRefExpr(context, &function, false, function.getType(), clang::VK_LValue, location);
            auto address = sema.BuildUnaryOp(nullptr, location, clang::UO_AddrOf, reference);
            if (address.isInvalid())
                return &original;
            templates.addArgument(clang::TemplateArgumentLoc(
                clang::TemplateArgument(&function, address.get()->getType()),
                address.get()));
            if (!entry)
                for (auto *parameter : function.parameters()) {
                    const auto type = parameter->getType();
                    templates.addArgument(clang::TemplateArgumentLoc(
                        clang::TemplateArgument(type),
                        context.getTrivialTypeSourceInfo(type, location)));
                }
        }
        clang::CXXScopeSpec scope;
        clang::ExprResult reference;
        if (entry) {
            reference = sema.CheckVarTemplateId(scope, { entry->getDeclName(), location }, entry, entry, location, &templates);
        } else {
            clang::LookupResult lookup(sema, helper->getDeclName(), location, clang::Sema::LookupOrdinaryName);
            lookup.addDecl(helper);
            lookup.resolveKind();
            reference = sema.BuildTemplateIdExpr(scope, {}, lookup, false, closure ? nullptr : &templates);
        }
        if (reference.isInvalid())
            return &original;
        llvm::SmallVector<clang::Expr *> arguments;
        auto name = closure ? callable_name(original, "lambda") : function.getQualifiedNameAsString();
        auto *origin = call_site(region, location, name);
        if (!origin)
            return &original;
        arguments.push_back(origin);
        unsigned first = 0;
        if (closure) {
            auto *operation = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&original);
            if (!operation || !operation->getNumArgs()) {
                diagnose(compiler_, location, "compose lambda requires a direct call operator invocation");
                return &original;
            }
            arguments.push_back(operation->getArg(0));
            first = 1;
        }
        for (unsigned index = first; index < original.getNumArgs(); ++index)
            arguments.push_back(original.getArg(index));
        auto invocation = sema.BuildCallExpr(nullptr, reference.get(), location, arguments, original.getRParenLoc());
        if (invocation.isInvalid())
            return &original;
        if (!context.hasSameType(invocation.get()->getType(), original.getType())) {
            diagnose(compiler_, location, "compose compiler bridge changed the source result type");
            return &original;
        }
        return invocation.get();
    }
    auto transform(clang::Stmt *statement, Region &region) -> clang::Stmt * {
        if (!statement)
            return nullptr;
        if (llvm::isa<clang::UnaryExprOrTypeTraitExpr, clang::CXXNoexceptExpr, clang::RequiresExpr>(statement))
            return statement;
        if (auto *construction = llvm::dyn_cast<clang::CXXConstructExpr>(statement)) {
            auto &constructor = *construction->getConstructor();
            for (unsigned index = 0; index < construction->getNumArgs(); ++index) {
                if (parameter_annotation(constructor, index, remount_marker))
                    check_remount(*construction->getArg(index));
                if (parameter_redecl_annotation(constructor, index, deferred_marker))
                    warn_retained_capture(*construction->getArg(index));
                parameter_lambda(construction->getArg(index), constructor, index, region);
            }
        }
        if (auto *expression = llvm::dyn_cast<clang::LambdaExpr>(statement)) {
            for (auto *&initializer : expression->capture_inits())
                if (initializer)
                    initializer = llvm::cast<clang::Expr>(transform(initializer, region));
            lambda_body(*expression, region, LambdaRole::Ordinary);
            return statement;
        }
        if (auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(statement))
            if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl());
                function && marked(*function, compose_marker)) {
                diagnose(
                    compiler_,
                    reference->getExprLoc(),
                    "compose functions require direct calls; ordinary function pointers do not preserve the composition protocol");
                return statement;
            }
        if (auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
            auto *callee = call->getDirectCallee();
            if (callee && !compatible(*callee))
                return statement;
            auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(callee);
            unsigned first = llvm::isa<clang::CXXOperatorCallExpr>(call) && method && !method->isStatic() ? 1 : 0;
            // Clang passes the explicit object as a regular argument.
            unsigned deferred_first = method && method->isExplicitObjectMemberFunction() ? 0 : first;
            for (unsigned index = deferred_first; index < call->getNumArgs(); ++index) {
                // The pattern's parameter positions can differ after expanding parameter packs.
                if (callee) {
                    auto &argument = *call->getArg(index);
                    if (parameter_annotation(*callee, index - deferred_first, remount_marker))
                        check_remount(argument);
                    if (parameter_annotation(*callee, index - deferred_first, remount_data_marker) &&
                        mount_bound(argument.getType()) && remount_diagnostics_.insert(argument.getExprLoc()).second)
                        diagnose(compiler_, argument.getExprLoc(), "remount item data contains an existing UI value; store the input data instead");
                }
                if (callee && parameter_redecl_annotation(*callee, index - deferred_first, deferred_marker))
                    warn_retained_capture(*call->getArg(index));
                if (index >= first && callee)
                    parameter_lambda(call->getArg(index), *callee, index - first, region);
            }
            for (auto child = statement->child_begin(); child != statement->child_end(); ++child)
                if (*child && !(*child == call->getCallee() && callee && marked(*callee, compose_marker)))
                    *child = transform(*child, region);
            if (!callee || call->isTypeDependent() || call->isValueDependent())
                return statement;
            bool content_call = marked(*callee, "vui.compose.content.call.v2");
            const bool hook = marked(*callee, hook_marker);
            if (marked(*callee, memo_action_marker)) {
                memoize_action(*call, region);
            } else if (hook || content_call) {
                if (hook && !region.context) {
                    diagnose(compiler_, call->getExprLoc(), "compose hooks require a compose function or content lambda");
                    return statement;
                }
                if (!call->getNumArgs())
                    return statement;
                auto last = call->getNumArgs() - 1;
                if (llvm::isa<clang::CXXDefaultArgExpr>(call->getArg(last))) {
                    auto name = content_call ? callable_name(*call, "Content") : std::string {};
                    if (auto *origin = call_site(region, call->getExprLoc(), name))
                        call->setArg(last, origin);
                }
            } else if (marked(*callee, compose_marker))
                return lower(*call, *callee, region);
            return statement;
        }
        for (auto child = statement->child_begin(); child != statement->child_end(); ++child)
            if (*child)
                *child = transform(*child, region);
        return statement;
    }
    void process(clang::FunctionDecl &function) {
        if (!function.doesThisDeclarationHaveABody() || function.isDependentContext()) {
            if (auto *compose = annotation(function, compose_marker); compose && !compose->isImplicit())
                valid_signature(function);
            return;
        }
        if (!processed_.insert(&function).second)
            return;
        if (runtime_owner(function))
            return;
        if (marked(function, call_marker) || marked(function, invoke_marker) ||
            marked(function, hook_marker) ||
            marked(function, "vui.compose.content.call.v2"))
            return;
        if (compiler_.getSourceManager().isInSystemHeader(function.getLocation()))
            return;
        auto *compose = marked(function, compose_marker);
        bool content = false;
        for (unsigned index = 0; index < function.getNumParams(); ++index)
            content |= content_parameter(function, index);
        if (function.isFromASTFile() && (!function.isTemplateInstantiation() || (!compose && !content)))
            return;
        if (!compatible(function) || (compose && !compose->isImplicit() && !valid_signature(function)))
            return;
        for (unsigned index = 0; index < function.getNumParams(); ++index)
            if (content_parameter(function, index)) {
                auto *closure = function.getParamDecl(index)->getType().getNonReferenceType()->getAsCXXRecordDecl();
                if (type_marker(function.getParamDecl(index)->getType().getNonReferenceType(),
                                "vui.compose.content.type.v2"))
                    continue;
                if (!closure || !closure->isLambda()) {
                    diagnose(compiler_, function.getParamDecl(index)->getLocation(), "compose content requires a concrete lambda type that preserves its composition protocol");
                    return;
                }
                auto *operation = closure->getLambdaCallOperator();
                if (!marked(*operation, compose_marker))
                    mark_content_body(*operation);
                process(*operation);
            }
        auto mangler = std::unique_ptr<clang::MangleContext>(compiler_.getASTContext().createMangleContext());
        std::string identity;
        llvm::raw_string_ostream symbol(identity);
        auto declaration = [&]() -> clang::GlobalDecl {
            if (auto *constructor = llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
                return { constructor, clang::Ctor_Complete };
            if (auto *destructor = llvm::dyn_cast<clang::CXXDestructorDecl>(&function))
                return { destructor, clang::Dtor_Complete };
            return &function;
        }();
        if (mangler->shouldMangleDeclName(&function))
            mangler->mangleName(declaration, symbol);
        else
            symbol << function.getQualifiedNameAsString();
        if (!function.isExternallyVisible()) {
            auto file = compiler_.getSourceManager().getPresumedLoc(function.getLocation());
            auto directory = compiler_.getVirtualFileSystem().getCurrentWorkingDirectory();
            if (file.isValid() && directory)
                symbol << ':'
                       << std::filesystem::path(file.getFilename()).lexically_relative(*directory).generic_string();
        }
        auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
        bool closure = method && method->getParent()->isLambda();
        bool context = compose || explicit_compose_context(function);
        Region region { hash(identity), 0, !closure || context, context };
        if (const auto *synchronous = synchronous_region(function))
            region = { hash(identity, synchronous->identity), 0, synchronous->allow_element, synchronous->context };
        clang::Sema::ContextRAII scope(compiler_.getSema(), &function);
        function.setBody(transform(function.getBody(), region));
    }
    void collect(clang::Decl *declaration) {
        if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(declaration)) {
            process(*function);
        } else if (auto *function = llvm::dyn_cast<clang::FunctionTemplateDecl>(declaration)) {
            process(*function->getTemplatedDecl());
            for (auto *specialization : function->specializations())
                process(*specialization);
        } else if (auto *context = llvm::dyn_cast<clang::DeclContext>(declaration)) {
            if (declaration->isFromASTFile())
                return;
            for (auto *child : context->decls())
                collect(child);
        }
    }

  public:
    Consumer(clang::CompilerInstance &compiler, std::string output)
        : compiler_(compiler), output_(std::move(output)) {}
    void HandleTranslationUnit(clang::ASTContext &context) override {
        if (output_.empty() || compiler_.getDiagnostics().hasErrorOccurred())
            return;
        vui::metadata::Components components;
        auto unit = bindgento::frontend::collect(
            context,
            [&](const std::string &module, const clang::FunctionDecl &function, bindgento::Declaration &decl, bindgento::frontend::Collector &collector) {
                if (!marked(function, compose_marker))
                    return;
                decl.extension = vui::metadata::compose;
                components.emplace(vui::metadata::Key { module, decl.identity }, component(function, collector));
            });
        if (!vui::metadata::write(output_, unit, components))
            diagnose(compiler_, {}, "cannot write Vui component metadata");
    }
    bool HandleTopLevelDecl(clang::DeclGroupRef group) override {
        for (auto *declaration : group)
            collect(declaration);
        return !compiler_.getDiagnostics().hasErrorOccurred();
    }
    void HandleInlineFunctionDefinition(clang::FunctionDecl *function) override {
        if (!function->getParentFunctionOrMethod())
            process(*function);
    }
    void HandleCXXImplicitFunctionInstantiation(clang::FunctionDecl *function) override { process(*function); }
    void HandleInterestingDecl(clang::DeclGroupRef group) override {
        for (auto *declaration : group)
            collect(declaration);
    }
};
}

auto vui_compose_consumer(clang::CompilerInstance &compiler, std::string output) -> std::unique_ptr<clang::ASTConsumer> {
    return std::make_unique<vui_compose::Consumer>(compiler, std::move(output));
}
