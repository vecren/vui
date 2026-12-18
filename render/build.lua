local vulkan = lito.tool("glslang")
local compute = lito.tool("glslang-compute")
if not vulkan and not compute then return end

local spirv = require("@lito.spirv")
local target = lito.target({ kind = "lib", name = "vui-render" })

local function build_shaders(backend, compiler, directory, shaders)
  if not compiler then return end

  local inputs = {}
  local content = {
    'module vui.render:' .. backend .. '.shaders;',
    'import vui.render.spirv;',
    'namespace vui::gpu::shaders {',
  }
  for _, shader in ipairs(shaders) do
    local file = directory .. "/" .. shader.source
    local result = spirv.compile({
      backend = "glslang", tool = compiler, language = "glsl",
      source = file, stage = shader.stage,
      target_env = "vulkan1.1", include_directories = { directory },
      output = file .. ".spv",
    })
    inputs[#inputs + 1] = result.spirv
    content[#content + 1] = "inline constexpr auto " .. shader.name .. " = decode({"
    content[#content + 1] = '#embed "@INPUT:' .. #inputs .. '@"'
    content[#content + 1] = "});"
  end
  content[#content + 1] = "}"

  local source = lito.write({
    output = "src/" .. backend .. "/shaders.cppm", inputs = inputs,
    content = table.concat(content, "\n") .. "\n",
  })
  lito.target_add_generated_source(target, source.output)
end

build_shaders("vulkan", vulkan, "shaders", {
  { name = "quad", source = "quad.vert", stage = "vertex" },
  { name = "shape", source = "shape.frag", stage = "fragment" },
  { name = "composite", source = "composite.frag", stage = "fragment" },
  { name = "present", source = "present.frag", stage = "fragment" },
  { name = "glyph", source = "glyph.frag", stage = "fragment" },
  { name = "glyph_color", source = "glyph_color.frag", stage = "fragment" },
  { name = "image", source = "image.frag", stage = "fragment" },
  { name = "backdrop_filter", source = "backdrop_filter.frag", stage = "fragment" },
  { name = "backdrop_composite", source = "backdrop_composite.frag", stage = "fragment" },
  { name = "effect_quad", source = "effect.vert", stage = "vertex" },
  { name = "effect_composite", source = "effect_composite.frag", stage = "fragment" },
  { name = "layer_composite", source = "layer_composite.frag", stage = "fragment" },
  { name = "layer_filter", source = "layer_filter.frag", stage = "fragment" },
  { name = "path", source = "path.frag", stage = "fragment" },
  { name = "path_mesh", source = "path_mesh.vert", stage = "vertex" },
  { name = "stencil", source = "stencil.frag", stage = "fragment" },
})

build_shaders("compute", compute, "shaders/compute", {
  { name = "canvas_pixels", source = "pixels.comp", stage = "compute" },
  { name = "canvas_texture", source = "texture.comp", stage = "compute" },
})
