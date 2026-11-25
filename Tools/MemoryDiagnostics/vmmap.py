"""Decode local VMMap CSV exports. VMMap's numeric columns are in KiB."""

import codecs
import csv
import io
import re

kColumns = {"size": "Size", "commit": "Committed", "private_commit": "Private", "working_set": "Total WS",
            "private_working_set": "Private WS", "shareable_working_set": "Shareable WS", "shared_working_set": "Shared WS"}
kAddress = re.compile(r"[0-9a-fA-F]{8,16}")
kNumber = re.compile(r"\d+|\d{1,3}(?:,\d{3})+")


def ReadText(path):
    data = path.read_bytes()
    if data.startswith((codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE)):
        return data.decode("utf-16")
    if data[:32:2].strip(b"\x00") and data[1:32:2] == bytes(len(data[1:32:2])):
        return data.decode("utf-16-le")
    try:
        return data.decode("utf-8-sig")
    except UnicodeDecodeError:
        return data.decode("cp1252")


def IndexColumns(row, required):
    header = {name.strip(): i for i, name in enumerate(row) if name.strip()}
    missing = set(required) - header.keys()
    if missing:
        raise ValueError("VMMap CSV missing columns: " + ", ".join(sorted(missing)))
    return header


def ParseFields(row, header, number):
    values = {}
    for metric, column in kColumns.items():
        index = header.get(column)
        value = row[index].strip() if index is not None and index < len(row) else ""
        if value and not kNumber.fullmatch(value):
            raise ValueError(f"VMMap line {number}, invalid KiB value for {column}: {value!r}")
        values[metric] = str(int(value.replace(",", "")) * 1024) if value else None
    return values


def DecodeVmmap(path):
    pid = None
    table = None
    categories, regions, parents, child_ranges = {}, [], {}, {}
    parent = None
    saw_detail = False
    for index, row in enumerate(csv.reader(io.StringIO(ReadText(path))), 1):
        if not row or not row[0]:
            continue
        if row[0] == "PID:":
            pid = int(row[1])
        elif row[0] in ("Type", "Address"):
            saw_detail = row[0] == "Address"
            keys = ["Type", "Size", "Committed", "Private", "Total WS"]
            if saw_detail:
                keys.extend(("Address", "Protection", "Details"))
            table = IndexColumns(row, keys)
        elif table is None:
            continue
        elif not saw_detail:
            if row[0] in categories:
                raise ValueError(f"Duplicate VMMap summary category: {row[0]}")
            categories[row[0]] = {"bytes": ParseFields(row, table, index), "line": index}
        else:
            address = row[table["Address"]].strip()
            if not kAddress.fullmatch(address):
                continue
            if len(row) <= max(table[key] for key in ("Type", "Protection", "Details")):
                raise ValueError(f"Truncated VMMap row at line {index}")
            start = int(address, 16)
            values = ParseFields(row, table, index)
            if values["size"] is None:
                raise ValueError(f"VMMap region at line {index} has no size")
            end = start + int(values["size"])
            if end > 2 ** 64 or end <= start:
                raise ValueError(f"VMMap region outside address range at line {index}")
            is_child = row[0] != row[0].lstrip()
            if not is_child:
                if start in parents:
                    raise ValueError(f"Duplicate VMMap allocation base: {start:#x}")
                parent = start, end
                parents[start] = end
            elif parent is None or not parent[0] <= start < end <= parent[1]:
                raise ValueError(f"VMMap child lies outside its parent at line {index}")
            else:
                child_ranges.setdefault(parent[0], []).append((start, end))
            regions.append({"address": f"0x{start:016x}", "end": f"0x{end:016x}", "parent": f"0x{parent[0]:016x}", "is_child": is_child,
                            "type": row[table["Type"]], "protection": row[table["Protection"]], "details": row[table["Details"]],
                            "bytes": values, "line": index})
    ordered = sorted(parents.items())
    if any(end > next_start for (_, end), (next_start, _) in zip(ordered, ordered[1:])):
        raise ValueError("VMMap parent regions overlap")
    for partition in child_ranges.values():
        ordered = sorted(partition)
        if any(end > next_start for (_, end), (next_start, _) in zip(ordered, ordered[1:])):
            raise ValueError("VMMap child regions overlap within an allocation")
    if pid is None or "Total" not in categories or not saw_detail or not regions:
        raise ValueError("Incomplete VMMap CSV: expected PID, summary and detail rows")
    totals = categories["Total"]["bytes"]
    if any(totals[key] is None for key in ("commit", "private_commit", "working_set")):
        raise ValueError("Incomplete VMMap total")
    return {"pid": pid, "categories": categories, "regions": regions}


def WriteCombine(vmmap):
    """Use child rows where a parent contains multiple committed protections."""
    by_parent = {}
    for region in vmmap["regions"]:
        by_parent.setdefault(region["parent"], []).append(region)
    totals = {key: 0 for key in ("commit", "private_commit", "working_set")}
    lines = []
    for group in by_parent.values():
        parent = group[0]
        if parent["type"] != "Private Data":
            continue
        children = group[1:]
        write_combine = [r for r in children if "WriteCombine" in r["protection"]]
        normal = [r for r in children if "WriteCombine" not in r["protection"] and int(r["bytes"]["commit"] or 0)]
        selected = write_combine if normal or "WriteCombine" not in parent["protection"] else [parent]
        for region in selected:
            for key in totals:
                totals[key] += int(region["bytes"][key] or 0)
            lines.append(region["line"])
    private = vmmap["categories"].get("Private Data")
    if private is None or not lines:
        return None
    remainder = {key: int(private["bytes"][key] or 0) - value for key, value in totals.items()}
    if min(remainder.values()) < 0:
        raise ValueError("WriteCombine detail exceeds Private Data summary")
    return totals, remainder, lines


def DetailCoverage(vmmap):
    """Compare only fields whose parent rows reconcile with VMMap totals."""
    source = vmmap["categories"]["Total"]["bytes"]
    deltas = {key: str(int(source[key]) - sum(int(row["bytes"][key] or 0) for row in vmmap["regions"] if not row["is_child"]))
              for key in ("commit", "working_set")}
    return {"availability": "available" if all(delta == "0" for delta in deltas.values()) else "partial",
            "summary_minus_parent_bytes": deltas}
