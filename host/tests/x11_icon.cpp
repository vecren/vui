module;
#include <rstd/test/gtest.hpp>
module vui.host;
import :platform.x11.icon;
import :window;
import rstd.test;

using namespace vui::host;
using namespace vui::host::detail;
using namespace rstd::prelude;

TEST(X11Icon, StraightArgbUndoesPremultipliedAlpha) {
    EXPECT_EQ(straight_argb(0xff336699u), 0xff336699u);
    EXPECT_EQ(straight_argb(0x00000000u), 0x00000000u);
    EXPECT_EQ(straight_argb(0x00ffffffu), 0x00000000u);
    EXPECT_EQ(straight_argb(0x80400000u), 0x80800000u);
    EXPECT_EQ(straight_argb(0x10ff2010u), 0x10ffffffu);
}

TEST(X11Icon, AppendsSizeThenRowMajorPixels) {
    Vec<unsigned long> data;
    const rstd::uint32_t pixels[] { 0xff000001u, 0xff000002u, 0xff000003u, 0xff000004u };
    EXPECT_TRUE(append_net_wm_icon(data, 2, usize(4), [&](usize i) {
        return pixels[i.to_primitive()];
    }));
    ASSERT_EQ(data.len(), usize(6));
    EXPECT_EQ(data[usize(0)], 2ul);
    EXPECT_EQ(data[usize(1)], 2ul);
    for (usize i {}; i < usize(4); i += usize(1))
        EXPECT_EQ(data[i + usize(2)], (unsigned long)pixels[i.to_primitive()]);
}

TEST(X11Icon, RejectsMismatchedOrEmptyImages) {
    Vec<unsigned long> data;
    auto pixel = [](usize) {
        return 0xffffffffu;
    };
    EXPECT_FALSE(append_net_wm_icon(data, 2, usize(3), pixel));
    EXPECT_FALSE(append_net_wm_icon(data, 0, usize(0), pixel));
    EXPECT_TRUE(data.is_empty());
}

TEST(X11Icon, PacksBitmapsOneAfterAnother) {
    const rstd::uint32_t small[] { 0x80400000u };
    const rstd::uint32_t large[] { 0xff000001u, 0xff000002u, 0xff000003u, 0xff000004u };
    const WindowIconBitmap bitmaps[] { { 1, 1, slice<rstd::uint32_t>::from_raw_parts(small, usize(1)) },
                                       { 2, 1, slice<rstd::uint32_t>::from_raw_parts(large, usize(4)) } };
    WindowIcon icon;
    icon.bitmaps = slice<WindowIconBitmap>::from_raw_parts(bitmaps, usize(2));
    auto data = net_wm_icon_data(icon, nullptr);
    ASSERT_EQ(data.len(), usize(3 + 6));
    EXPECT_EQ(data[usize(0)], 1ul);
    EXPECT_EQ(data[usize(1)], 1ul);
    EXPECT_EQ(data[usize(2)], 0x80800000ul);
    EXPECT_EQ(data[usize(3)], 2ul);
    EXPECT_EQ(data[usize(4)], 2ul);
    EXPECT_EQ(data[usize(8)], 0xff000004ul);
}
