# Sequential render graph

`Engine/Renderer/RenderGraph.h` provides a graph for one frame or rendering operation.
The initial integration records the existing bloom and tone-map passes in `PostProcessor`.

The design follows two references:

- The repository's `feature/render_graph` prototype supplied the concepts of named passes,
  declared inputs and outputs, compilation, and culling from externally visible outputs.
- Unreal's [RDG guide](https://dev.epicgames.com/documentation/en-us/unreal-engine/render-dependency-graph-in-unreal-engine)
  informed the separation of setup from deferred execution, explicit resource parameters,
  imported resources, validation, and single-use execution. This implementation uses the
  documentation as an architectural reference; it does not copy Unreal source code.

## Contract

Import existing `Image` and `Buffer` objects. Handles are typed and graph-local; importing
the same object twice returns the same handle, and both imports must agree on initial
contents. Imports hold references but do not extend resource lifetime through GPU fences.
The resource owner must keep every submitted resource alive until GPU completion.

Each pass declares every imported resource it uses, including resources captured directly
by its callback. `RenderGraphPassContext` resolves declared handles during the callback.
It cannot detect GPU accesses made through undeclared raw pointers captured by user code.

Access modes apply to the entire image or buffer:

| Access | Meaning |
| --- | --- |
| `Read` | Consumes the latest prior contents. |
| `Write` | Replaces all prior contents; previous writers may be culled. |
| `ReadWrite` | Consumes and modifies prior contents, including partial writes and attachment loads. |

Pass declaration order defines resource versions. A read sees the latest preceding write,
or the import's initial contents when they are `Defined`. Reading `Undefined` contents is
an error even if a writer appears later or the reader would eventually be culled. Arbitrary
forward references are intentionally unsupported: this rule makes versions unambiguous
and makes the dependency graph acyclic by construction.

`Compile()` records RAW, WAR, and WAW dependencies. It then walks data-producing edges
backward from marked external outputs and `NeverCull` passes. Ordering-only hazards do not
keep overwritten values alive. Retained callbacks execute sequentially in declaration order.
Mark outputs explicitly: importing a scratch image does not make every write observable.

`Execute()` compiles if necessary. A graph executes once; build a new graph for the next
frame. Any setup or compilation error prevents all callbacks. A callback failure stops
subsequent callbacks but does not undo commands already recorded or submitted. The first
error is logged with `EE_CORE_ERROR` and remains available through `GetError()`.
Cached compilation revalidates imports. Execution checks each retained pass's declared
resources immediately before its callback and verifies marked outputs before returning success.
Mutation after compilation, recursive execution, foreign handles, duplicate accesses,
invalid imports, and undeclared resource resolution are rejected without exceptions.

## Example

```cpp
using namespace Elixir::Renderer;
RenderGraph graph;
const auto scene = graph.ImportTexture("Scene", sceneImage);
const auto output = graph.ImportTexture("Output", outputImage, ERGInitialContents::Undefined);
graph.AddPass(
    "ToneMap",
    {.Textures = {{scene, ERGAccess::Read}, {output, ERGAccess::Write}}},
    [scene, output](const RenderGraphPassContext& pass)
    {
        // Resolve resources and record commands with the existing graphics API.
        // RecordToneMap supplies explicit transitions, barriers, and submission.
        return RecordToneMap(pass.GetTexture(scene), pass.GetTexture(output));
    }
);
graph.MarkExternalOutput(output);
graph.Execute();
```

## Scope and next steps

This stage imports whole resources and schedules callbacks on one thread. Resource creation,
transient allocation, aliasing, subresource tracking, automatic barriers, GPU queue scheduling,
and parallel recording are not implemented. Callbacks retain responsibility for image layouts,
pipeline stages, access masks, command buffers, and GPU lifetime management. A C++ dependency
does not substitute for a GPU memory barrier.

The next stage can add access-specific GPU usage declarations and subresources before
deriving barriers. Transient allocation and parallel recording require those contracts first.

The graph's out-of-line public API uses `ELIXIR_API` for Windows DLL export/import. Unit tests
use mock resources and do not require a window. The post-processing integration test reads
back Vulkan pixels and compares them with independently calculated bloom and tone mapping.
