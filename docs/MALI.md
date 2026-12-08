# Mali and PowerVR GPUs

What a phone whose GPU is not Adreno lacks, and what the host does about it. Every row names the code, so a log from a phone can be read against it.

**Nothing here has been measured on a device in this fork.** The workarounds were ported from [ak48835small/nx2android-mtk](https://github.com/ak48835small/nx2android-mtk), which measured them on a Mali-G610 (Blasphemous 2, 2026-11). The port compiles in the same places, but per the repository's rules a workaround that has not run on a device is not a supported one: read the log lines below and report what your phone says.

## What the GPU lacks, and what the host does

| The GPU | What the replay assumes | What the host does |
|---|---|---|
| No BC textures (`textureCompressionBC` off) | BC1-BC7 are sampled as they are, as on the console | Decodes them on the CPU at upload into RGBA8 (BC1, BC2, BC3, BC7), R8 (BC4), R8G8 (BC5) or RGBA16F (BC6H): `gfx_vk_tex.c` `bc_decode` over `nxnative/dm/gfx/tex/nvn_bc.c`. That is 2 to 8 times the guest's bytes in the GPU, bounded by `DM_VK_BC_MAX_MB` (below) |
| No custom border colour without a format (`customBorderColorWithoutFormat` off, though `VK_EXT_custom_border_color` is there) | A sampler carries any border colour, in `VK_FORMAT_UNDEFINED` | A colour that is not transparent black falls back to transparent black, and the first 8 are logged `[RED]` (`gfx_vk_tex.c` `make_sampler`) |
| No linear filtering of some formats (Mali filters no 32-bit float) | A game's linear sampler over one is legal | Such samples take the sampler's nearest twin, as integer views already did (`vk_fmt_linear`, `gfx_vk_exec_descriptors.inc`), logged once |
| Descriptor limits: older Bifrost Mali reports 16 samplers and 16 sampled images a stage, where Adreno reports 64 and more | A shader may bind as many as it was translated for | `gfx_vk_shader.c` logs `[RED]` with the shader's key and the counts when its layout asks for more than the device allows; the device's own limits are printed at start-up. Splitting a stage over more sets does not help, so a shader over the limit cannot run |
| MediaTek's gralloc hands an AHardwareBuffer's handle over with **several fds**, and only one of them is the mappable dma-buf | The first fd is the dma-buf, as on Adreno | `gfx_vk_core.c` `ahb_fd` takes an fd only if it maps the whole range the caller is about to map, prefers one whose `/proc/self/fd` link names a dmabuf or gralloc, and logs the ones it rejects |
| The GPU does not see CPU-cached writes to a hardware buffer | What the CPU wrote is what the GPU reads | The `zc_flush` quirk (`gfx_vk_quirks.c`, on for Mali) cleans the pages the CPU wrote before each submission with `dc civac`. The instruction is probed once behind a SIGILL handler, so a device that does not permit cache maintenance at EL0 says so in the log and goes on |
| Vulkan 1.1 without `VK_KHR_dynamic_rendering`, `VK_EXT_robustness2`, `VK_EXT_depth_clip_control` or `VK_GOOGLE_display_timing` | — | All were already optional: render pass objects, dummy views, the host's own clip, frame pacing on the fences. The start-up log names each extension the device has not |

## The decoded textures' budget

A device without BC draws a Switch game only through images decoded on the CPU, at 2 to 8 times the guest's bytes. `DM_VK_BC_MAX_MB` (start-up, a profile or `env.txt` may set it; default 2048 MB on such a device, no limit on one that samples BC) bounds what they may take:

- Over the budget, the decoded images the GPU drew more than 4 presents ago go, oldest first (`gfx_vk_tex.c` `bc_trim`). One that is drawn again is decoded again from the guest's bytes, which its pool keeps.
- An image the GPU wrote is never dropped this way: it holds a write the guest's memory does not.
- The default is a guess, not a measurement: it is what an 8 GB phone can give a game whose own pools take 2 to 4 GB. On a smaller phone lower it, or close other apps.

`vk_tex_sweep` prints the state every 3000 presents, next to the images' line:

```
[vk] BC textures decoded on the CPU: 412 live, 1830 MB of 2048 MB (DM_VK_BC_MAX_MB), 2890 decoded so far, 640 MB dropped
```

## Zero copy on MediaTek's gralloc

A pool's pages become an AHardwareBuffer's, mapped at the guest's address. What is specific to MediaTek:

- **Several fds in one handle.** `ahb_fd` tries each of them at the full size the pool needs, so a metadata fd or a fence that maps a page and no more is not mistaken for the dma-buf. Without that check a pool silently falls back to copied memory, which is correct and slow.
- **CPU cache maintenance.** A zero-copy page the CPU wrote is cleaned before each submission (`zc_flush`). `dc civac` cleans and invalidates, so the CPU's next read comes from memory rather than a line the GPU has since written.

## What the log says

The lines to look for, in the order they cost the least to rule out:

- `[RED] hardware buffer handle (N fds): fd I does not map … bytes` — that fd of the handle is not the buffer; the one after it is taken.
- `[RED] hardware buffer handle (N fds): none of them maps … bytes` — no fd of a pool's handle maps, so that pool is copied at every submission.
- `[RED] CPU cache maintenance (dc civac) not permitted at EL0` — the zero-copy pages are not cleaned; expect stale geometry.
- `[RED] a sampler's border colour (…) needs customBorderColorWithoutFormat` — that sampler reads transparent black at its border.
- `[RED] a BC texture (…) is drawn into through a view of format …` — the game compresses on the GPU; the decoded image takes those writes as texels. Not emulated.
- `[RED] shader … (stage N) binds … ; this GPU allows …` — a shader this device cannot bind; its draws are skipped.
- `BC textures decoded on the CPU: …` — the budget's state, above.

## The porter and the installer

- A profile's `requires bcn` no longer refuses an install on a GPU without BC textures. The installer says what happens instead, and warns when the device has under 6 GB of RAM.
- A pack that names Mesa's Turnip (`DM_VK_DRIVER`) is flagged on a device whose GPU is not Adreno: Turnip offers no device there and the app falls back to the phone's own driver.

## Also ported

- `copy_back` (`gfx_vk_core.c`): a pool's pages go back on anonymous memory with one copy (`mremap` of a filled mapping), where it took two.
- `thread_info`'s kernel state (`compat/darwin_compat.c`): `/proc/self/task/<tid>/stat` is read at most once a millisecond per calling thread. The guest's preemption path asks on every SVC that wakes a thread.

## What is not done

- **No device run.** Everything above is code, not a measurement, in this fork.
- **Writes into BC textures** (a game that renders into a BC texture through a view of its block size) are named in the log and not emulated: the stand-in of `DM_VK_BC_DRAW` needs the image itself to be compressed.
- **`ReadTexels` of a BC texture** returns zeros when it is decoded on the CPU (it logs `[RED]`).
- **A stage over the device's descriptor limits** cannot be made to run by splitting its sets.
