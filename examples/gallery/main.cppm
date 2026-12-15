export module vui.examples.gallery.app;
#if LITO_FEAT_WEBGPU
export import :web;
#else
export import :desktop;
#endif
