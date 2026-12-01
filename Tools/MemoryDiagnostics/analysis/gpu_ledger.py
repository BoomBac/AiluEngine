"""Managed physical backing and inventory native requirements are separate measurements."""


def InventoryNativeIdentity(resource, fallback="anonymous"):
    allocation = resource.get("allocation") or {}
    if allocation.get("managed") and allocation.get("allocation_id"):
        return "allocation:" + str(allocation["allocation_id"])
    return resource.get("shared_backing_id") or resource.get("native_resource_id") or fallback


def ManagedPhysicalBytes(ledger):
    if not ledger or not ledger.get("available"):
        return None
    total = 0
    for row in ledger["classes"]:
        reserved, live, retiring, free = (int(row[key]) for key in ("reserved_bytes", "live_bytes", "retiring_bytes", "free_bytes"))
        if min(reserved, live, retiring, free) < 0 or reserved != live + retiring + free:
            raise ValueError("GPU physical ledger violates capacity conservation")
        total += reserved + int(row["committed_bytes"])
    return total
