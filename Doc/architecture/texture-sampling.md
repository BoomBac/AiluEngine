# Texture sampling

## Ownership and binding

`RHI/Types/Sampler.h` owns the backend-independent sampler description, comparison enum, validation, canonical
normalization/hash/equality and opaque `SamplerHandle`. Min/mag/mip filters are independent; comparison is explicit.
Anisotropy one disables anisotropic filtering; higher values require linear min/mag/mip and device support.
New RHI requests reject invalid enums, nonfinite values, reversed LOD intervals and unsupported combinations before
normalization/cache lookup. Normalization removes signed zero and inactive comparison/border fields. Mip `None` is
explicitly unsupported; callers can constrain the LOD interval instead. Min/max filtering is capability gated.

`Render/SamplerTypes.h` declares the reflected legacy filter/wrap enums, `SamplerDesc` and `TextureSamplingSettings`, independently of Texture.
These authoring types remain distinct from `RHI::SamplerDesc`. `Texture` owns the default legacy authoring `Render::SamplerDesc`. GPU resource release/recreation preserves these authoring settings.
`FilterMode` and `WrapMode` remain compatibility accessors over the same descriptor. Defaults are trilinear/repeat,
matching the previous Standard Lit raster sampler. Texture assets persist defaults in `TextureImportSetting::_sampler_desc`.
Sampling changes do not change pixel data and are intentionally excluded from the texture pixel-artifact hash.

The writable sRGB authoring state remains separate from resolved physical format. Ordinary 2D/3D and cube constructors
retain their existing conventions; the legacy texture adapter does not reinterpret an already-resolved format from that flag.
RenderTexture derives its sRGB metadata from all supported resolved sRGB formats, including BGRA, and refreshes it on pool reuse.
Imported artifacts preserve their exact mip payload count; ordinary legacy mip>1 construction retains its full-chain convention.

`Material` owns per-property `TextureSamplingSettings`: inherit texture defaults, override the complete descriptor,
and optionally disable automatic view mip bias. Overrides replace the texture sampler; they are not added to it.
Settings survive material copy/instances and are serialized on `AssetTextureBinding::_sampling`. Absent fields in old
assets retain defaults. GPU indices and the derived view mask are not serialized.

The reflected authoring descriptor and its persisted field layout remain compatible. `Render/LegacySampler.h` converts
them deterministically into the common descriptor, retaining historical finite fallback and LOD/anisotropy clamp policy.
It does not enable comparison. This adapter is the only compatibility policy; the new RHI API is strict.

`D3DDescriptorMgr` owns a dedicated `D3DSamplerCache`, its shader-visible SAMPLER heap and mutex-protected canonical
description cache. Hash buckets compare complete descriptions. Identical states reuse a handle/index. Entries are immutable and remain alive until GPU-idle descriptor-manager
shutdown; no texture or material holds a descriptor allocation to free. This first implementation has a hard limit of
2048 distinct cached states per context lifetime and throws on exhaustion. There is no eviction or heap rollover.
Continuous global/view bias changes do not allocate sampler states. Handles include a cache owner identity and cannot
resolve in another live cache. They are not serialized and expire with their creating context. GraphicsContext exposes
`GetOrCreateSampler`, `GetSamplerCapabilities` and a temporary handle-to-index binding bridge. Bare legacy indices remain
an adapter for the existing shader ABI until binding migration.

DX12 static and dynamic samplers use the same conversion. Dynamic border components must lie in [0,1]; static border
colors are limited to transparent black, opaque black and opaque white. Unsupported requests fail explicitly.
FL12_0 guarantees min/max filtering; the optional FL11_1 subset is conservatively reported unsupported.
The eight existing fixed static samplers additionally preserve their historical inactive native fields, keeping their
serialized root-signature bytes unchanged. This compatibility palette does not change canonical keys or general conversion.

Command buffers bind both the SRV/UAV and sampler heaps. Graphics, Compute and DXR root signatures expose
`g_material_samplers` at `s0, space11`. Fixed utility samplers remain at `s0..s7, space0`; their single definition is
`D3DStaticSamplers.h`. The fixed shadow sampler retains Less comparison, linear min/mag, point mip and opaque-black
border. New RHI callers can request comparison samplers, including Greater for reversed depth, without changing defaults.
Shader artifact keys include the sampler-binding ABI version so old root signatures cannot be hydrated silently.

## Material consumers

Standard Lit uploads six sampler indices (albedo, normal, roughness, metallic, specular, emission) and an automatic-bias
mask into each draw's material constants. Texture sampler revisions invalidate frame constant-block caches.
The transient Compute/DXR `MaterialData` has a 240-byte stride and five sampler indices; the original 128-byte prefix offsets stay
unchanged. GI material and triangle-light emission evaluations use these samplers consistently.

Custom shaders can include `material_sampling.hlsli`, obtain indices through `Material::GetTextureSamplerIndex` or
`GraphicsContext::GetSamplerIndex`, and supply the indices in their own constants. Automatic material index upload is
currently the Standard Lit contract, not a general shader naming/reflection convention.

Default Compute 2D/array texture bindings expose all mips (and array slices). Explicit subresource bindings retain a
single mip/slice. This is necessary for mip bias and explicit LOD to work on ordinary Compute texture bindings.

Physical textures created by `RHIDevice::CreateTexture` bind through explicit typed views and `BindingSetDesc`;
they do not provide legacy default views. The old Compute texture setters and reflected legacy 3D bindings require
the `Texture3D` wrapper and explicitly reject a physical 3D texture instead of casting its dimension to a wrapper type.

### Standard Lit per-slot UV transforms

Standard Lit owns six full `(scale.x, scale.y, offset.x, offset.y)` vector properties: `_AlbedoTexUV`, `_NormalTexUV`,
`_RoughnessTexUV`, `_MetallicTexUV`, `_SpecularTexUV`, and `_EmissionTexUV`. Missing properties default to `(1,1,0,0)`;
`Material::GetTextureUVTransform` also returns identity when an older/custom shader does not declare that property.
Existing material vector serialization stores these full values without changing texture import recipes or sampler state.

The frame material block derives a six-bit `_TextureUVTransformMask` in the same slot order as the raster sampler indices.
`MaterialData` appends six float4 transforms followed by this mask and alignment padding. `ResolveMaterialUV` uses the original
UV when a slot's bit is unset, so a zero-initialized legacy GPU block remains identity. An enabled slot evaluates
`uv * scale + offset`, including zero, negative and tiny finite scales. Scale-minus-one encoding is deliberately avoided:
subtracting one from a tiny float scale can round to minus one and destroy that scale when reconstructed.

Forward/deferred/voxel shading, depth/shadow/motion-vector alpha tests, existing Compute/DXR material slots, GI and triangle-light
emission sampling use the matching slot transform. CPU trace bindings own full transforms in the immutable material snapshot;
surface and triangle-emitter evaluations apply them before texture addressing/filtering. CPU/GPU emissive-triangle candidate
filters use transformed UV corners, and the existing candidate cache includes the emission transform. Normal/specular maps
remain outside the current CPU/Compute/DXR path-material evaluator; this change does not add new normal/BSDF behavior.
Original Object/BOX height/color evaluation retains its source object-coordinate contract and does not consume these UV0 transforms.

Live Link accepts optional `base_color_uv_transform`, `normal_uv_transform`, `roughness_uv_transform`, `metallic_uv_transform`,
and `emission_uv_transform` fields in Engine UV coordinates. Present fields require exactly four finite float-representable
numbers; absent fields and Specular remain identity. The complete authored input and current material transforms qualify
reuse proofs. The server advertises `material_uv_transform_v1` so producers can retain baking for older peers.

Standard Lit raster materials also support `_RoughnessChannel` and `_MetallicChannel`: 0..3 select RGBA and 4 selects RGB luminance.
Both fields occupy existing constant-buffer padding; absent values retain the legacy R channel and the buffer remains 256 bytes.
Live Link validates optional `roughness_channel` / `metallic_channel` integer fields and advertises `material_scalar_channel_v1`.
Preview export can retain original images for proven multiplicative 2D expressions and publish channel, factor and per-slot UV parameters;
this does not add arbitrary expression evaluation to the standard shader or establish equivalent routing in CPU/DXR material evaluators.

Live Link additionally advertises `preview_emission_v1` for a restricted white-Transparent plus Emission recipe. Its independent
`blender_dust` shader uses additive RGB with destination alpha preserved, no depth write, and no surface-scattering/shadow pass.
It evaluates the authored finite Fresnel/ramp/spatial controls and adds emitted radiance attenuated by the current RGB medium transmission.
The material owns copied control matrices; producer dependency tracking resends the material when referenced controls change.
This route does not implement general Blender transparent closures or alter Standard Lit's buffer layout.

## Bias policy

- `Renderer::SetTextureMipBias` / `GetTextureMipBias`: atomic manual offset, default zero, snapshotted into view constants.
- `Camera::SetAutoTextureMipBiasEnabled`: per-view switch, default true, persisted for scene cameras.
- Automatic DLSS bias: `log2(actual_render_width / output_width)`.
- Automatic FSR bias: `log2(actual_render_width / output_width) - 1`.
- Non-SR/resolved fallback: automatic bias zero. Provider selection alone does not activate the compensation.
- Raster material bias: manual plus automatic when the slot opts in; otherwise manual only.
- ShadowCaster: manual only. Probe captures do not use SR automatic bias.
- Compute/DXR material and GI sampling: explicit LOD plus manual bias; no raster SR footprint compensation.

The native sampler adds its own mip bias, including for `SampleLevel`; shaders must not add the texture bias again.
Explicit shader LOD/bias remains additive. Hardware performs final LOD/resource clamping.

## Original Object/BOX height normals

Standard Lit's `_NormalHeightParameters` is an optional per-material float4: signed strength, world-space distance,
BOX blend and mode (zero for existing tangent normals; one for source Object/BOX height; two for height plus RGB).
Modes one and two reuse the
Normal texture slot with explicit source sRGB/linear interpretation. The source coordinate frame is Z-up,
recovered as `(object.x, -object.z, object.y)` from imported Ailu geometry. Normal mode is stored in the material's
existing vector-property serialization; absent values remain zero. No new resource owner or texture slot exists.

Forward, deferred and voxel vertex paths carry local position/normal. `object_box_bump.hlsli` evaluates repeating
BOX projections with their source blend/orientation and derives the world-space surface gradient without using
atlas UVs or tangents. Raster view bias adjusts the sampled footprint; source texture sampler bias remains additive.
The Live Link importer selects anisotropic filtering for height maps. Unsupported height graphs retain baked normals.
Mode two also samples base color from this same original image when an opaque single Principled closure's RGB input
is exactly the height texture's Color output (including a zero-factor RGB Mix). It keeps the baked albedo as fallback
for existing Compute/DXR material consumers. Color adjustments, layered closures and linked alpha retain baking.

The transient `MaterialData` retains its original prefix layout. It accepts only tangent normal handles, so Renderer omits
the Normal handle when a raster material uses BOX height mode. Current Compute/DXR consumers do not apply normal
textures; adding height evaluation there requires an explicit matching contract. This feature does not establish
general Blender closure/lighting parity.
Path tracing currently starts from LOD zero: negative bias cannot recover more detail without a ray-footprint baseline.

Camera frame preparation resets temporal history when effective bias changes. Path-tracer history includes manual bias
and texture sampler revisions. SceneView's Camera panel exposes Global Mip Bias, Auto SR Mip Bias and the effective value.
Manual renderer bias is runtime state; it is not currently persisted in EngineConfig.

## Validation

`SamplerSmoke` covers cache reuse and normalization, native GPU address/filter/LOD results, slot settings persistence,
legacy defaults, instance inheritance, resolved Camera policy/history resets, raster PNG/DDS capture and clean shutdown.
Run `Test/AnalyzeSamplerSmoke.py <run-directory>` to numerically validate the raster captures. Keep captures beside the
executable in a fresh directory. These checks do not replace DLSS/FSR temporal-quality or Editor interaction acceptance.

`RhiSamplerTypesSmoke` validates the pure C++ contract without platform headers. `RhiSamplerDx12Smoke --output <fresh F: directory> [--gbv]`
tests the production cache/converter, native descriptors, independent GPU sampling/PCF oracle, fixed static/dynamic
parity, forced hash collisions, concurrent hits and capacity exhaustion while GPU work is held behind an incomplete fence.
Native descriptor dumps record actual CreateSampler inputs; they do not read descriptors back from the GPU heap.
Anisotropy mapping/center sampling and reversed-depth comparison checks do not establish slanted texture quality or
whole-scene shadow visual acceptance. Keep all test outputs under `F:/AiluEngine/TestArtifacts/`.
