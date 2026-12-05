export module vui:units;
import :types;
import rstd;
using namespace rstd::literals;

export namespace vui {
enum class ByteUnit : Serial {
    B = 1,
    kB = 1'000,
    MB = 1'000'000,
    GB = 1'000'000'000,
    TB = 1'000'000'000'000,
    PB = 1'000'000'000'000'000,
    EB = 1'000'000'000'000'000'000,
    KiB = 1ull << 10,
    MiB = 1ull << 20,
    GiB = 1ull << 30,
    TiB = 1ull << 40,
    PiB = 1ull << 50,
    EiB = 1ull << 60,
};

constexpr auto bytes_per(ByteUnit unit) -> Serial { return Serial(unit); }

constexpr auto bytes_in(Serial bytes, ByteUnit unit) -> Scalar { return Scalar(bytes) / Scalar(bytes_per(unit)); }

constexpr auto byte_unit_symbol(ByteUnit unit) -> rstd::ref<rstd::str> {
    switch (unit) {
    case ByteUnit::B:
        return "B"_str;
    case ByteUnit::kB:
        return "kB"_str;
    case ByteUnit::MB:
        return "MB"_str;
    case ByteUnit::GB:
        return "GB"_str;
    case ByteUnit::TB:
        return "TB"_str;
    case ByteUnit::PB:
        return "PB"_str;
    case ByteUnit::EB:
        return "EB"_str;
    case ByteUnit::KiB:
        return "KiB"_str;
    case ByteUnit::MiB:
        return "MiB"_str;
    case ByteUnit::GiB:
        return "GiB"_str;
    case ByteUnit::TiB:
        return "TiB"_str;
    case ByteUnit::PiB:
        return "PiB"_str;
    case ByteUnit::EiB:
        return "EiB"_str;
    }
    rstd::panic("invalid byte unit");
}
} // namespace vui
