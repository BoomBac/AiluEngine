# Aerosol weather map (M4)

An optional spatially varying aerosol medium independent of cloud coverage, cloud type, cloud density, and wind. It is disabled by default and does not change legacy sky/fog or M4 defaults. It requires procedural sky and M4 Distant Atmosphere; set Cloud Airlight Distance to a suitable range for distant shafts (up to 10 km). Ordinary LocalFogVolumeComponents are independent and additive.

## Asset contract

Import a **256 x 256 RGBA8_UNORM**, linear, uncompressed data image (Content = Data, sRGB off, Readable on, mipmaps off recommended). Color import may perform alpha dilation, which invalidates numeric channels. R stores peak extinction, G center height, B half thickness; A unused. The asset is a separate Texture2D, not the cloud coverage/shape/detail textures or blue noise. The map covers a rectangular world-XZ extent including both end texel centers; outside it aerosol is exactly zero. Coordinates are not implicitly tied to any cloud region. Global wind does not move this authorable map; explicit weather map animation/advection is deferred and must not modify static artist masks without permission.

Environment > Volumetric Cloud Regions > Atmosphere and Cloud Airlight contains the enable, texture, min X/Z, extent X/Z, extinction max, height offset, center height range, half width range and scattering albedo. Defaults reproduce the prototype encoding: R*0.0002/m, G*1024m + offset, B*1600m. Invalid/missing/zero-R maps are ignored, with no atmosphere local-injection pass solely for an empty aerosol field. A scene can still use explicit local fog volumes; those keep their existing behavior.

## Profile and lighting

At each XY column in world XZ, a bilinear sample supplies peak extinction P, center C and vertical half width W. Let q=(Y-C)/max(W,1 m) and k=1-.49*saturate(P/.0001). Added extinction is P*saturate((1-q*q)/k), scattering = extinction times the configured single scattering albedo. It participates in the existing M4 local fog directional/self-shadow visibility, SH source and extinction, not a second additive god-ray compositor. The map does not infer true relative humidity from cloud density. An upstream artistic or meteorological source can generate it; the prototype map was a mathematical compression of three explicit aerosol volumes only.

The asset reference and settings persist in scene and prefab documents and dependency tracking. Nonzero status is cached by asset snapshot/revision; vertex and shader inputs are bounded. No Engine runtime references are added to RenderingData.h (only EnvironmentRuntimeData is involved).
