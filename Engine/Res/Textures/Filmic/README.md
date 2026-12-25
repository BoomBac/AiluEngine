# Fixed Blender Filmic data

These textures reproduce Blender 5.0.1's `Linear Rec.709` → `sRGB / Filmic / None` display transform, with exposure 0 and gamma 1.
Filmic configuration/LUT authors include Troy James Sobotka and the contributors credited by Blender's color-management configuration.
The local Blender source distribution's OpenColorIO notice is retained in `LICENSE.txt`. Exact configuration, source LUT and generated DDS hashes are in
`provenance.json`; the runtime does not require Blender or an OpenColorIO DLL.

Regenerate with the selected Blender Python environment (PyOpenColorIO 2.4.2 and numpy):

```text
python Tools/GenerateBlenderFilmic.py --config <blender>/datafiles/colormanagement/config.ocio --license <blender-source>/release/license/OpenColorIO.txt
python Test/AnalyzeBlenderFilmic.py
```

`filmic_desat.dds` is RGBA32F, 1089×33, no mips: x = B + 33×G, y = R. Shader `Load` fetches four lattice points for exact tetrahedral interpolation.
`filmic_curve.dds` is RGBA32F, 4096×2, no mips; its scalar curve is replicated into RGB and uses linear clamp filtering.
Both assets use the uncompressed floating-point import path; quantizing or compressing these data invalidates the reference contract.

The log2 shaper covers the original 25-stop allocation, followed by the desaturation LUT, normalization by 0.66 and the base Filmic contrast curve.
The lookup result is encoded sRGB. `ToneMappingPS` removes that encoding before the Engine's existing final output encoding.
Exposure and color grading remain before this transform; artist gamma remains after it. Filmic is appended as enum value 4, preserving older serialized modes.

`Test/Fixtures/Filmic/ocio_oracle.json` contains independent OCIO CPU results, including saturated, negative, neutral and logarithmically distributed HDR values.
`ToneMappingSmoke` and its numeric analyzer cover actual shader output and floating-point/production packed targets. GPU and scene lighting parity require runtime evidence.
