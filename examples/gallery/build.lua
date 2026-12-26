local glslang = lito.tool("glslang")
if not glslang then return end

local spirv = require("@lito.spirv")
local target = lito.target({ kind = "lib", name = "vui-gallery" })
local includes = { "../../render/shaders" }
for _, entry in ipairs(lito.target_preprocessor_environment(target).include_directories) do
  table.insert(includes, entry)
end
local shader = spirv.compile({
  backend = "glslang", tool = glslang, language = "glsl",
  source = "shaders/mirror.frag", stage = "fragment", target_env = "vulkan1.1",
  include_directories = includes, output = "shaders/mirror.spv",
})
local source = lito.write({
  output = "canvas_effect_shader.cppm", inputs = { shader.spirv },
  content = [[export module vui.examples.gallery:canvas_effect_shader;
import vui.render.spirv;

namespace examples::gallery::detail {
inline constexpr auto mirror_spirv = vui::gpu::shaders::decode({
#embed "@INPUT:1@"
});
}
]],
})
lito.target_add_generated_source(target, source.output)
