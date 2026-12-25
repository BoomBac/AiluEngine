# Static VDB density import

Drag a `.vdb` file onto a writable folder in the Editor Asset Browser. It is imported without the 2D texture settings dialog: the result is a
`Texture3D` asset and a project-owned native `.ailuvolume` payload. A preconverted `.ailuvolume` can be dropped directly, without the converter.
No cloud render feature or World/Environment binding is changed by import.

## Optional OpenVDB tool (Windows)

Install an x64 OpenVDB SDK with Blosc support, e.g. `vcpkg install openvdb:x64-windows`. Build the independent tool, for example:

```powershell
cmake -S Scripts/VdbImport -B out/vdb -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" "-DVCPKG_TARGET_TRIPLET=x64-windows"
cmake --build out/vdb --config Release
```

Copy `AiluVdbConvert.exe` and its matching release dependency DLLs next to the trusted `Editor.exe` (vcpkg normally stages them beside the converter).
The normal Engine, Editor and Player builds do not look up or link OpenVDB. The editor looks for the converter only next to the current executable;
it does not execute arbitrary tools from an asset, working directory or PATH. A conversion runs with a two-minute time limit and writes only in a
new temporary directory. Asset Browser runs that conversion in the existing worker pool; cancellation prevents publication and terminates its own converter.
Only validated native-payload upload and the existing save transaction run on the owner thread. If the converter is absent, use the standalone converter on a machine which has the SDK and import the result instead:

```powershell
AiluVdbConvert input.vdb new-output.ailuvolume
```

The converter accepts one FloatGrid named `density` with affine index-to-world coordinates; other grids are not sampled. Empty grids, level sets,
nonzero sparse background, non-affine transforms, negative or non-finite density, and values above 65504 are rejected. Units, axes and numeric density magnitude are not
altered; only round-to-half changes precision. Dense storage is restricted to the grid's active index bounds, at most 256 voxels on each axis.
The source file cap is 128 MiB; the output data cap is 32 MiB. Shape export/authoring, vector or animated grids, generated mips and package cooking
are not part of the first import path. On Windows, the OpenVDB SDK must be able to round-trip the source path through its narrow filename API.

## Native payload contract

All fields are little endian. The 128-byte header is eight bytes `AILUVOL\x01`, three `u32` extents, three `i32` active minima (source indices),
and twelve binary64 values. The twelve values are a 3 by 4 affine matrix stored row-major. Its input is a **local voxel-center index**, starting
at (0,0,0), with unit strides; the output is in the source VDB's world units and axes. The last column is the source-world center of the first
texel, not its lower corner. The remaining bytes are precisely width × height × depth little-endian R16_FLOAT texels, X fastest. There is no
padding or trailer. `ReadVolumeTextureMetadata` inspects the native header using the owner asset's resolved source payload path, without reading
all texels. Reopening the project hydrates the texture from its native payload via the regular asset loader and does not decode VDB again.
