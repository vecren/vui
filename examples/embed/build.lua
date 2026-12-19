local scanner = lito.tool("wayland-scanner")
if not scanner then return end

local target = lito.target({ kind = "bin", name = "vui-embed-viewer" })
for _, output in ipairs({
  { "client-header", "xdg-shell-client-protocol.h" },
  { "private-code", "xdg-shell-protocol.inc" },
}) do
  lito.run({
    tool = scanner,
    cwd = ".",
    args = { output[1], "@INPUT:1@", "@OUTPUT:1@" },
    inputs = { "protocol/xdg-shell.xml" },
    outputs = { "include/" .. output[2] },
  })
end
lito.target_add_generated_include(target, "include")
