# Historical replay fixtures

`vmmap.csv` preserves the historical summary and 35 WriteCombine parent rows plus one child row from the 63-second sample. PIDs and virtual addresses are replaced. `heap.umdh.txt` preserves one UMDH record's size and overhead with synthetic addresses and module name. `wddm-range.json` preserves a confirmed 96 MiB shadow allocation with synthetic region/event identifiers. `private-rw-deltas.csv` preserves the 23 ordered commit deltas with a synthetic base and omits full stacks. `oracle.json` stores exact integer bytes.

| Fixture | SHA256 |
|---|---|
| `vmmap.csv` | `69f3f2c7b4559330cef5270c48b66e7ce2e1ef2011b1b4d34d989ae41a02250b` |
| `heap.umdh.txt` | `131da632aecca220f7099039cf89c3d02faef8a6e859c09e3a884790e7b82530` |
| `wddm-range.json` | `2202167c0a2e42dab35c2b789a30ee08443e6282a08fa9e1232af381d4b1209b` |
| `private-rw-deltas.csv` | `1e034d6c0fcd0365b2a0c1ea1088e4d354e02ea2a38784b81c304e00ccd3d972` |
| `oracle.json` | `6c646d84b3d1bb3b3c491d9d4a9c86d08efb5fbb42f3dd929522f5bf0dddbeb2` |
