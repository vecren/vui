module vui.host:web.math;
import wasmto;

namespace vui::host {
[[wasmto::bindgen(import, js_namespace("Math"), js_name("exp"))]]
auto host_exp(double x) noexcept -> double;
[[wasmto::bindgen(import, js_namespace("Math"), js_name("pow"))]]
auto host_pow(double x, double y) noexcept -> double;
[[wasmto::bindgen(import, js_namespace("Math"), js_name("sin"))]]
auto host_sin(double x) noexcept -> double;
[[wasmto::bindgen(import, js_namespace("Math"), js_name("cos"))]]
auto host_cos(double x) noexcept -> double;
[[wasmto::bindgen(import, js_namespace("Math"), js_name("tan"))]]
auto host_tan(double x) noexcept -> double;
[[wasmto::bindgen(import, js_namespace("Math"), js_name("atan2"))]]
auto host_atan2(double y, double x) noexcept -> double;
[[wasmto::bindgen(import, js_namespace("Math"), js_name("hypot"))]]
auto host_hypot(double x, double y) noexcept -> double;
[[wasmto::bindgen(import, js_namespace("Math"), js_name("cbrt"))]]
auto host_cbrt(double x) noexcept -> double;

[[wasmto::bindgen(import, js_namespace("Math"), js_name("log"))]]
auto host_log(double x) noexcept -> double;
[[wasmto::bindgen(import, js_namespace("Math"), js_name("log1p"))]]
auto host_log1p(double x) noexcept -> double;

extern "C" double log(double x) { return host_log(x); }
extern "C" double log1p(double x) { return host_log1p(x); }
extern "C" double sin(double x) { return host_sin(x); }
extern "C" double cos(double x) { return host_cos(x); }
extern "C" double tan(double x) { return host_tan(x); }
extern "C" double atan2(double y, double x) { return host_atan2(y, x); }
extern "C" double hypot(double x, double y) { return host_hypot(x, y); }
extern "C" double cbrt(double x) { return host_cbrt(x); }
extern "C" double exp(double x) { return host_exp(x); }
extern "C" double pow(double x, double y) {
    if (x == 1 || (x == -1 && __builtin_isinf(y)))
        return 1;
    return host_pow(x, y);
}
}
