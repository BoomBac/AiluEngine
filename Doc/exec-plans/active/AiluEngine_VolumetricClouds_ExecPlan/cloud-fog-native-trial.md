# Windows cloud/fog trial

The cloud/fog lookdev was tested in a separate Vulkan renderer. This PR ports its
shared density, local fog solar visibility and 50% lower-cloud sky contribution,
not the standalone weather scenes or full offline aerial compositor. This is a
DX12 Editor trial. Windows frame parity, camera TAA and hardware cost are not yet
validated.

## Run

Build matching Engine/Editor binaries from this branch, then launch Editor from
PowerShell with $env:AILU_CLOUD_FOG_TRIAL set to fair, broken, or overcast.
Choose a Deferred perspective camera, procedural sky, directional sun and a known
fog setup. A wide landscape with fixed exposure is more useful than changing the
exposure to find a shaft. Remove the environment variable and restart for the
original behavior. The trial does not edit project assets or scene defaults.

## Boundaries

- VolumetricClouds schedules the trial solar bake before VolumetricFog_LightInject.
  Visible clouds and the bake evaluate the same trial density. A transient
  128×128 RenderGraph image is read by fog through an explicit SRV dependency.
  The bake uses a fresh map each frame; no offline screenshot data is consumed.
- Cloud transmittance is applied only to directional fog lighting after the
  normal cascade shadows. Ambient, extinction and local lights are unchanged.
  Above the cloud base, out of coverage, invalid bake samples,
  missing assets/light or unsupported shallow sun, retain legacy fog lighting.
- Trial tile reuse and atlas-fed fog history are disabled for first acceptance.
  Camera TAA is not disabled. Atlas GPU time, motion and temporal convergence
  require native Editor measurement. This does not change the Vulkan branch.
- The same weather selection drives visible clouds and the shadow bake, but
  these native presets do not reproduce the exact procedural valley, the
  offline authored apertures, or the offline ground/aerial transport.

- Deferred surface lighting reuses the same atlas for direct sunlight only.
  It does not attenuate IBL, ambient, other lights or forward transparents.
  Set AILU_CLOUD_SURFACE_SHADOWS=0 before launch for a same-weather A/B test.

## Windows gates

1. Rebuild matching DLL and Editor, compare the non-opt-in path with stock.
2. Check the three presets at fixed lighting/exposure. Confirm the producer
   and both consumers (fog injection and Deferred Lighting) in the RenderGraph;
   verify legacy fallback outside atlas coverage or without a directional sun.
3. Capture a static frame, camera move and stop, cut, and changing sun with
   TAA on/off. Time atlas bake and fog passes separately before optimizing.
