local vecjs = lito.tool("vecjs")
if not vecjs then return end

local target = lito.target({ kind = "bin", name = "vui-js-run" })
local page = lito.run({
  tool = vecjs,
  cwd = ".",
  inputs = { "counter.tsx" },
  outputs = { "counter.vjs" },
  args = {
    "build", "@INPUT:1@", "--jsx-runtime=vui/jsx-runtime",
    "--external=vui", "--external=vui/jsx-runtime", "--outfile=@OUTPUT@",
  },
})
lito.target_add_metadata(target, page.outputs[1])
