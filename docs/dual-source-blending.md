# Dual-source framebuffer blending

This is a local implementation of the framebuffer blending approach from
[h5nlol's Android renderer work](https://github.com/h5nlol/GRportStaticRecomp/commit/b43fa24663d18301859780fee05fb1a50d5bd595),
not a merge of that tester round. The shared idea is to let Vulkan's blender
combine the new fragment with the pixel already in the target, instead of
making the fragment shader read that pixel and do the blend itself.

## Which shaders get a variant

`shadertool/dsb.py` examines the translated GLSL before gameplay. It accepts
fragment shaders whose last color operation fits `X + dst * Y` in each color
and alpha channel: `X` is the color to add, `Y` is the multiplier for the old
color, and `dst` is the old pixel. The matcher checks that the final
multiply-add keeps the channels in order and that earlier work does not
use the old pixel. Shaders that discard pixels, write depth, use unsupported
control flow in `main`, or do not match the expected half-precision rounding
pattern keep the base path.

The optional shader has two outputs for the same render target. One sends
`X` and the other sends `Y` to Vulkan's blender. To preserve destination
alpha, it sends `X = 0` and `Y = 1` for alpha. The shader still takes the same
inputs except that it no longer reads the old pixel. See the
[shader ABI](../runtime/gxm/SHADER_ABI.md#optional-dual-source-variant) for
the output locations and file format.

Upstream estimates `X` and `Y` by evaluating the shader with different
values for `dst`, then uses GPU probes to detect cases that do not fit that
formula. We match a narrower set before gameplay, without those probes or
their GPU telemetry. We did not bring over upstream's NaN/Infinity
sanitization. The GPU blender and the original shader can round differently,
so the result need not match bit for bit even for an eligible draw.

## When the runtime uses it

The base shader is the default. `GXM_FBF_DSB=1` opts in on a GPU with Vulkan
`dualSrcBlend`, at least one dual-source attachment, and blend support for
RGBA16F, a 16-bit floating-point color format. Even then, a draw needs an
RGBA16F target, a valid optional module, and no active blend equation from
the game itself. The game's color write mask still applies. If the variant
is missing, fails to load, or fails to create a Vulkan pipeline, the runtime
uses the base path for that draw.

Both paths can draw in the same render pass. The original path keeps its
synchronization for reading the old pixel. The dual-source path skips the
extra read barrier on drivers that need it for base draws. Transfer commands
still synchronize at the render pass boundaries rather than inside the
subpass.

## How builds carry it

- The offline shader tool and the Android bootstrap recipe compile and
  validate the variants before gameplay. The PC builder uses the recipe from
  the target APK, so Android can import the resulting ZIP instead of
  compiling on the device. The original shader stays available for every
  variant.
- Each variant is a separate `<hash>.dsb.spv` file. Its byte size is in the
  shader manifest and sidecar, and the sidecar records a truncated SHA-1
  digest. Android's compiled-build ZIP importer and the macOS bootstrap
  verify the size and digest. They reject stray variants that are not in
  the manifest. These are consistency checks, not proof that a ZIP is trusted.
- Standard Android CI checks that the APK's SPIR-V filenames match its
  packaged manifest and that variant sizes match. The runtime loader checks
  the declared size and SPIR-V header when loading a variant; it does not
  recompute the digest at load time.
- The guest ABI and cache schema did not change. Compiled builds still need
  to match the receiving APK's cache keys; compare those keys before telling
  users that an older cache can be reused.

## What this does not bring over

This renderer change does not bring over the upstream widescreen, camera,
general input, or fiber stack changes, and does not address the
[Poco hang](https://github.com/notquite28/gravity-rush-recomp/issues/9).
The fork adapts [Android save selection](../BUILD.md#choose-an-installed-save)
and [previous-run diagnostics](../BUILD.md#share-diagnostics-after-the-game-closes)
separately; neither requires dual-source blending.
See the [test instructions](../BUILD.md#test-dual-source-framebuffer-blending)
and [Retroid results](../PROGRESS.md#dual-source-blending-checks) for what was
checked and what still needs a matched comparison.
