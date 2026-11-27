# AiluBuildUI

Standalone Windows Forms frontend for `AiluBuild.exe`. It calls the existing CLI with direct process arguments and reads its `AILUBUILD_EVENT` progress events; build and validation rules remain in AiluBuild.

From the repository root:

```powershell
dotnet run --project Tools/AiluBuildUI/AiluBuildUI.csproj
```

Select the project file, the matching `AiluBuild.exe`, and a saved profile. The advanced section exposes the less common engine/player/config/report/build-id/clean arguments. `verify` uses the Output / Package picker as an existing package directory. For `collect`, that picker selects the directory where `collect-report.json` is written. Build output must satisfy AiluBuild's project `Build` directory safety rule; leave it blank to use the profile's default output.

To create a standalone publish directory:

```powershell
dotnet publish Tools/AiluBuildUI/AiluBuildUI.csproj -c Release -r win-x64 --self-contained false
```

The UI can be launched independently of the Editor. It does not replace the Editor's Build Profiles window.

The native **Report History** button opens summary/comparison JSON produced by [ReleaseTools](../ReleaseTools/README.md) in a read-only window. The report viewer preserves null/unavailable fields and keeps logical asset bytes separate from physical package bytes. History is stored only in the directory explicitly supplied to the ReleaseTools CLI.
