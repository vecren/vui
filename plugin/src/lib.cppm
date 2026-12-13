module;
#include "consumer_fwd.hpp"

export module vui.compose.plugin;
import std;

export auto vui_compose_consumer(clang::CompilerInstance &compiler, std::string output) -> std::unique_ptr<clang::ASTConsumer>;
