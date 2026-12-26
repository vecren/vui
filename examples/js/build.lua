local target = lito.target({ kind = "bin", name = "vui-js-run" })
local bundle = false
for _, definition in ipairs(lito.target_preprocessor_environment(target).definitions) do
  if definition == "LITO_FEAT_BUNDLE=1" then bundle = true end
end
if not bundle then return end

local page = lito.run({
  tool = lito.host_tool(target, "vecjs-host", "vecjs"),
  cwd = ".",
  inputs = { "counter.tsx" },
  outputs = { "counter.vjs" },
  args = {
    "build", "@INPUT:1@", "--jsx-runtime=vui/jsx-runtime",
    "--external=vui", "--external=vui/jsx-runtime", "--outfile=@OUTPUT@",
  },
})
lito.target_add_metadata(target, page.outputs[1])
