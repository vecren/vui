# Vui

Vui is a declarative UI framework for C++. A component reads state and returns a
description of the UI. An event handler can update that state. Vui tracks the reads
so it can revisit the parts of the composition that depend on the change.

## Guide

Start with [Layout in Compose and TSX](guide/layout.md) to build a title row,
size a menu or choose a layout for the available space. To expose C++ controls
to TSX, see [Native components in TSX](guide/native-components.md).

In a native application, you can [attach the debug service](guide/debugging.md) to a window
to read its semantic tree and interact with controls.

## Reference

Look up [packages and C++ modules](reference/index.md) or see the
[`vui-mcp` reference](reference/vui-mcp.md) for automation tools.
