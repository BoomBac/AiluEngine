# Historical capture recipes

The archived commands and scripts are tied to Windows and the captured versions. The path variables below refer to an isolated run, its verified PID, and its output directory. Before attaching, compare the PID, creation time, and executable path with the run manifest. Work against a copied runtime and project. Set `TRACY_NO_DBGHELP_INIT_LOAD=1` on the launch environment and retain the scene argument `--scene project://Surfel/02_RedFloor_WhiteWall.almap`. Release or stop only the debugger and target created for that run. Debugger launch, UST, suspension and dump operations require explicit authorization.

## VMMap CLI

```powershell
& $vmmap -accepteula -p $target_pid $vmmap_csv
```

Validated with VMMap 3.4 at approximately 45 and 63 seconds after launch. Check export completion, `PID:` in the CSV, and totals for Commit, Private and Total WS. An empty or wrong-PID export fails the capture. The baseline is a live sample without debugger or UST. Capturing consumed a few seconds and up to about 1.2 MiB per CSV in this investigation. VMMap reports KiB values and emits parent/detail rows. Count each parent once.

## UMDH and frozen heap

The historical startup command armed UST in the isolated target's PEB before application initialization and detached. The PEB offset below is specific to the captured Windows x64 version. Review it against symbols before reuse. An ordinary process without startup UST can produce a VMMap snapshot. Meaningful allocation stacks require a separately launched, explicitly authorized UST run.

```powershell
$env:_NT_SYMBOL_PATH = $symbol_paths
& $cdb -xe cpr -c 'r @$peb; ed @$peb+0xbc (dwo(@$peb+0xbc)|0x1000); dd @$peb+0xbc L1; qd' $editor $project --scene $scene
& $umdh "-p:$target_pid" "-f:$before_umdh"
& $cdb -pv -p $target_pid -c ".dump /ma $dump_path; q"
& $umdh "-p:$target_pid" "-f:$after_umdh"
& $cdb -z $dump_path -c "!heap -s $heap_base; !heap -hl $heap_base; q"
```

`heap-accounting/frozen/cdb-launch.log`, `dump.log`, `cdb-full-walk.txt`, and `capture-times.csv` preserve the observed actions. Detect the UST flag in the startup debugger output, test both UMDH brackets, require `Dump successfully written` and a complete offline walk. Select the heap base from the capture and verify it against VMMap detail. The dump took about ten seconds and is 3.08 GB. It pages in memory, so its adjacent VMMap cannot serve as the normal working-set baseline. The initial broad live CDB walk timed out. Offline walking completed successfully.

Offline, `historical_replay.py` reads the dump, calibrates the stack offsets against the matched UMDH records, and verifies the restored LFH/NT accounting. `recover_missing_stacks.py` is the original deeper symbolization path. Run it only on a staged directory because it writes result files beside its inputs. It bounded scope by requested bytes and stack-marker validation and joined the first non-allocator frame by module address. `llvm-symbolizer --version`, `llvm-readobj --coff-debug-directory <PE>` and `llvm-pdbutil dump -summary <PDB>` identify the symbolizer and PE/PDB pair. Require matching GUID and age. Driver frame offsets remain available when private symbols are unavailable.

## Virtual address and WDDM trace

Build the retained extension in a copy of the candidate directory (`build.cmd` calls `vcvars64.bat`, then `cl` with Debugging Tools headers). Update the `.load` path in the selected `.cdb` script to the staged DLL. The most complete recipe is `writecombine/vad-origin-140525/continued/trace.cdb`. `writecombine/private-rw-origin-142358/trace.cdb` targets ordinary read/write regions. Use the corresponding source and build file because protection filters differ.

```powershell
& $cdb -G -cf $commands $editor $project --scene $scene
# From a separate shell, after reading the exact child PID and creation time:
& $vmmap -accepteula -p $target_pid $vmmap_csv
```

Attach callbacks after the system initial breakpoint. The successful WDDM run took three snapshots approximately 35, 60, and 88 seconds after Editor readiness. Record both ends of each VMMap capture and the debugger's monotonic clock. Validate by reconstructing the final live intervals and checking them against the same-PID VMMap in byte units. CDB offsets are specific to the archived Win32U and D3D12Core builds. Preserve pointer identity, event order, thread identity, and matched entry/return. The precise run trace was 3.2 MB. The ordinary read/write trace was 266 KB. Debugger stops substantially affect timing and should be separate from L0/L1.

The earliest call-stack-only pass matched `CHeap::Map` and WDDM `Lock2` return addresses. Those observations identified associated regions without proving their full byte count. The extended `CreateAllocation` entry/return replay tracks actual commit-span differences and stores unmap/decommit events. The old debugger truncated address formatting through its varargs output. The preserved extension preformats full-width addresses through `snprintf`. A 1 MiB decommit during VMMap export is reconciled using the recorded export-start tick. Missing symbols are reported at module level. The inactive kernel ETW attempt failed with `0x80070514`. ETW collection was not required for this successful local recipe.

The snippets reconstruct the historical operator steps from retained logs and scripts. M0 reruns only offline analysis. High-perturbation launch and capture commands were executed during the original investigation and are not re-executed as part of M0.
