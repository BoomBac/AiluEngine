# Snow Texture Crystal T1 — Deferred integration

Date: 2026-12-26, BoomBac / RTX 5070, DX12 Debug, 1280×720, native offscreen Editor. This is an independent material preset, not accumulated snow.

## Contract and implementation

- Existing material asset SnowSurface / SnowSurfaceOptics / SnowSurfaceCrystal unchanged. New engine://Materials/Snow/SnowSurfaceTextureCrystal.alasset is opt-in. Strength 1 default, 1.5 optional; grain scale 1 default, 0.25–4; substrate roughness existing; polished GGX alpha remains .03.
- Shared AL_SNOW_GLINT variant; no new variant, RT, Compute pass or shader notification batch. A dedicated BC7 moments texture t27 and reflected sampler index are used in Geometry/Forward. Material.cpp only resolves the optional index when present; ordinary six slots and masks unchanged. Geometry emits world crystal normal and variance-faded projected area, not a resampled deferred texture. A channel second moment remains used through area fade.
- FP16 GBuffer3.a T1 tag 0x5800..0x67ff (128..2047), 5-bit F0 (0..0.062) and 7-bit projected area (0..0.5); 4096/4096 independent IEEE half round-trips; existing V2 and V3 ranges preserved. Area quantization max error .001969 vs V3 .008065. GBuffer2 B/A zero for snow; GBuffer1.a perceptual roughness unchanged. Deferred/SSR tagged values loaded without interpolation. RT GI/RTXDI read GBuffer3.rgb and GBuffer2.z for anisotropy, untouched.
- Actual Texture2D artifact 2048×2048, BC7 UNORM format 98, linear, 12 mip, 5,592,432-byte payload SHA256 adfa416a18f4cbcb84dc03c6e13fa6bd48697b55e1ee1ef803c56a1fc761b274 identical to supplied precompressed DDS. No generic importer modifications.
- Shader validation: actual ps_6_1 with -HV 2018, standard/forward/deferred ordinary and V2 binaries six of six byte-identical SHA256 to baseline; native variants compiled. Extra artificial SSRResolve AL_SNOW_OPTICS without its declared variant is not a supported runtime mode. Existing AL_SNOW_GLINT startup native RootBindings passed, cold and warm. Real RenderDefaults queues 242 +25 (+1 Renderer); no overflow. Cold shader load136.21s, warm81.76s in first replay; normal build succeeded with cmake --build --preset build-debug. No build-develop, commit or push.

## Native render and timing

Four courtyard sample types: flat, slope, curved sphere, cylindrical tile samples alongside ordinary geometry. Initial slope incorrectly faced away; corrected fixture is a distinct run, not silently compared. Clip 0.01–1000m, captured GameCamera explicit GUID and camera position/forward; Pass capture checked stable VP and position. Camera relayout used standalone Editor scenes for Near/Far rather than treating retained SceneView camera on scene switch as GameCamera. All results below real render pass timestamps with 15 queries per arm, median, warm actual screenshot. No claim about other vendors or Vulkan.

| Scene | V3 Geometry / Lighting ms | T1 1× | T1 1.5× |
| --- | ---: | ---: | ---: |
| Direct fixed | .2407 / 1.6494 | .2424 / 1.6480 | .2412 / 1.6464 |
| Overcast | .2423 / 1.6467 | .2432 / 1.6461 | .2414 / 1.6582 |
| Point | .2417 / 1.6585 | .2430 / 1.6632 | .2429 / 1.6628 |
| Multi | .2442 / 1.6678 | .2450 / 1.6676 | .2462 / 1.6620 |
| Near | .1920 / 1.8907 | .1967 / 1.9905 | .1965 / 2.0032 |
| Far | .2306 / 1.6117 | .2337 / 1.6127 | .2325 / 1.6083 |
| Macro | .1582 / 1.8708 | .1647 / 2.0344 | .1654 / 2.0417 |

Mixed fixed: V2 10,983 / V3 11,567 / T1 29,650 / standard 869,400 pixels, all same native GBuffer3. Interior snow GBuffer2 B/A nonzero count zero; exclude one-pixel edge ambiguity because GBuffer2/3 captures are separate frames. Material-tag capture and designated camera readback passed. At courtyard coverage negligible incremental time; near +.105ms, macro 1× +.170ms / 1.5× +.178ms: more pixels enter existing polished lobe, rather than Geometry sample cost. Macro 1× grain2× .1639 / 2.0158ms (+.151ms).

## Appearance and slow displacement

Near sample distance .33m vertically, same fixed plane, 0/0.2/1/8/25/50mm camera translation. Actual stable VP and positions read back; register each HDR image through inverse VP and known world plane y=.85, comparing only valid eroded interior 547,530–575,680 pixels. Discrete positions, not continuous full-speed motion.

| Variant | linear RGB MAE 0 / .2 / 1 / 8 / 25 / 50 mm | P99 at 50 mm |
|---|---|---:|
| V3 | .01329 / .02452 / .03357 / .04612 / .03053 / .03151 | .09649 |
| T1 1× | .00184 / .01662 / .03574 / .00877 / .03808 / .01596 | .15047 |
| T1 1.5× | .00953 / .01518 / .00920 / .01376 / .03094 / .02269 | .22699 |

T1 smoother in mean, not uniformly more stable in high-percentile error; 1.5× more extreme residual. Near mean projected area V3 .005427, T1 .004700, 1.5× .007088; nonzero projected area 7.67%, 53.10%, 58.04%; HDR luma P99.9 1.389/1.618/1.868, max 8.63/3.66/4.50.

Macro exact prior candidate relative plane distance .1m, camera z−.3, pitch25°, vertical FOV38°, constant light/exposure, same snow substrate.

| Variant | mean area | HDR luma mean | P99.9 | P99.99 | max |
|---|---:|---:|---:|---:|---:|
| V3 | .016250 | 1.12017 | 3.251 | 13.355 | 29.768 |
| T1 1× | .013958 | 1.11943 | 2.558 | 5.166 | 10.750 |
| T1 1.5× | .020974 | 1.12140 | 3.241 | 7.054 | 15.884 |
| T1 grain1.5×, strength1 | .017703 | 1.12032 | 3.058 | 7.741 | 20.179 |
| T1 grain2×, strength1 | .019450 | 1.12144 | 3.496 | 9.216 | 20.732 |

Macro visual: V3 sharper but visibly larger sparse round patches; default T1 finer and smoother, weaker rare high-luminance peaks. Grain2×, strength 1× is the most promising visual candidate because it restores small visible crystalline speckles without changing exposure or bulk albedo; not the default and dynamic grain2× not yet measured. Both methods remain individually available. User acceptance pending, not an unconditional aesthetic win.

Evidence: F:/AiluEngine/TestArtifacts/SnowT1Deferred_20261226 (AbiAudit.json, ValidationAudit.json, NearMotionAudit.json, NearMacroOpticsAudit.json, build-debug.log, Runs receipts + native image files, SnowT1_MacroNativeCrops.png). CY GTX1050 low-end validation separate/pending this note; exact static DXIL/actual GPU status distinct.

## CY GTX1050: actual low-end DX12 Debug comparison (2026-12-26)

Same T1/V3 mainline integration as above verified from synced source: T1 material engine GUID de473710-984e-46fa-9512-1fa8a78eb903, moments texture GUID 563aadb0-7eb1-4d9a-b0ff-4a07ac3d53e2, assetdb, t27 sampler binding, disjoint FP16 5+7-bit tag. Incremental build-debug Editor passed, Material.cpp rebuilt and Engine/Editor linked (21s; minimum F free 5.54 GiB). No additional cleanup or mainline source change. The same BoomBac portable Direct/Multi/Near fixture (all 84 imported asset GUIDs matched on CY) was copied to an independent F-drive project with engine resource snapshot. This is the original portable fixture, not the later corrected slope or Macro fixture. Native offscreen DX12 1280×720, GTX1050 2GB, same Debug Editor/Engine binary and disabled FSR; fixed delta 1/60. Deferred stencil enabled. Cold shader and first asset import were slow; actual measured native passes are after readiness and a 9s warmup after each material arm. 15 rolling timing observations per arm.

| Case (snow coverage) | Variant | Geometry median ms | Deferred median ms | Sum of pass medians ms | Median of paired sum ms (sample min–max) |
|---|---|---:|---:|---:|---:|
| Direct (~3.7%) | V3 | 2.5650 | 22.0207 | 24.5857 | 24.5751 (24.1524–24.8765) |
| | T1 1x | 2.5752 | 21.9120 | 24.4872 | 24.4887 (23.8775–24.8329) |
| | T1 1.5x | 2.5782 | 22.4512 | 25.0295 | 25.0417 (24.3639–25.4002) |
| | Mixed | 2.5764 | 22.2035 | 24.7799 | 24.7799 (24.4769–25.2393) |
| Multi (~3.7%) | V3 | 2.5680 | 22.4071 | 24.9751 | 24.9756 (24.4282–25.3680) |
| | T1 1x | 2.5898 | 22.3740 | 24.9638 | 24.9438 (24.5437–25.1629) |
| | T1 1.5x | 2.5910 | 22.3029 | 24.8939 | 24.9157 (24.5856–25.1941) |
| Near (~70.3%) | V3 | 1.9743 | 27.8376 | 29.8119 | 29.8231 (28.7687–30.5317) |
| | T1 1x | 2.0571 | 27.9930 | 30.0501 | 30.0752 (29.1264–30.5097) |
| | T1 1.5x | 2.0525 | 27.6615 | 29.7140 | 29.7056 (29.3774–30.3113) |

Direct/Multi actual camera position [0,2.3,-4.2], pitch18°, VFOV48°. Multi scene GUID independently verified and V3 Tone RGB(A) difference from Direct ~42.42/255 confirms distinct lighting. Near actual [-1.35,1.18,-.67], pitch25°, VFOV38°; the first same-process switch returned stale Direct camera metadata and was rejected, then Near warm standalone launch passed with the same binary and assets. All 10 accepted arms completed four native GBuffer2/3, Lighting, Tone captures (40 total) plus render.capture_view; camera position and orientation checked against native Pass metadata and stable projection. Both accepted runs use Editor SHA e4d5b37c7447c59ce142a3143db45e4a4821446b0b6386bc6ffa226432d68f99 / Engine SHA 670cbbd0358da0e506af97f64b3c01374a8242e9b026d12befdb33d2046da71f. No severe D3D12 error, DXC failure, PSO unavailable or notification overflow in valid runs; the first missing include attempt was fixture-only, corrected and not counted. Harness explicitly terminates its own offscreen Editor after RPC completion; process exit code1 is not a normal shutdown claim. No user process closed.

Near median paired total T1 1x +0.2521ms (~+0.85%), geometry +0.0828ms, deferred +0.1554ms. Direct 1x -0.0864ms, Multi -0.0318ms; 1.5x Direct +0.4666ms, Multi -0.0599ms, Near -0.1175ms. Rolling minimum/maximum overlap: do not infer a speedup or stronger quality being faster from noise. These are two pass costs, NOT entire frame FPS or Release timings. Near quality and F0/area tag validation are more meaningful than distant tiny snow coverage:

| Near | Snow pixels | Nonzero area pixels | Mean area | Snow HDR mean luma | HDR P99.9 |
|---|---:|---:|---:|---:|---:|
| V3 | 648024 | 49623 | .005407 | 1.0690 | 1.3997 |
| T1 1x | 647956 | 343678 | .004699 | 1.0704 | 1.6218 |
| T1 1.5x | 648051 | 376737 | .007103 | 1.0717 | 1.8886 |

All snow F0 codes are 9, decoded F0=.018; Near GBuffer2.BA is zero on snow for all arms. Mixed simultaneously has V3 11557, T1 22677, ordinary/empty 887366 pixels. Interior snow BA zero also in all Direct/Multi arms; 0–5 nonzero values at silhouette edges arise in separately captured jittered frames, not claimed bitwise identical. Actual CY Texture artifact format=98 BC7_UNORM, dims 2048x2048x1, 12 mips, linear 1, payload 5,592,432 B exact byte equality to original DDS payload (SHA256 adfa416a18f4cbcb84dc03c6e13fa6bd48697b55e1ee1ef803c56a1fc761b274).

Evidence: F:/AiluEngine/TestArtifacts/SnowT1Mainline_CY_20261226/fixture (CY_SnowT1_RawTimings.csv, CY_SnowT1_GBufferAudit.json, CY_SnowT1_GBufferTags.png, CY_SnowT1_NativeComparison.png, Runs/Direct_retry/{Direct,Multi}, Runs/Near_hot/Near). 150 timing observations. Original project remains unchanged. CY did not re-run Macro, dynamic grain/motion, corrected slope, overcast/point/far-only, 360p, Vulkan, Release, or viewport UI. No accumulation or extra Compute pass. This is a low-end GPU cost and opt-in encoding/visual integration check, not a new aesthetic acceptance.