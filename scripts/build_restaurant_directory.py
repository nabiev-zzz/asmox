#!/usr/bin/env python3
"""Build a compact ASMOXX restaurant directory from an Osmium GeoJSONSeq export."""
import json
import os
import sys
from datetime import datetime, timezone
from pathlib import Path


def coordinates(value, found):
    if isinstance(value, list):
        if len(value) >= 2 and isinstance(value[0], (int, float)) and isinstance(value[1], (int, float)):
            found.append((float(value[0]), float(value[1])))
        else:
            for child in value:
                coordinates(child, found)


def center_of(geometry):
    if not isinstance(geometry, dict):
        return None
    found = []
    coordinates(geometry.get("coordinates"), found)
    if not found:
        return None
    return (
        sum(point[0] for point in found) / len(found),
        sum(point[1] for point in found) / len(found),
    )


def first(tags, *keys):
    for key in keys:
        value = tags.get(key)
        if isinstance(value, str) and value.strip():
            return value.strip()
    return None


def main():
    source = Path(sys.argv[1])
    target = Path(sys.argv[2])
    imported_at = datetime.now(timezone.utc).replace(microsecond=0).isoformat()
    records = {}
    allowed = {"restaurant", "fast_food", "cafe", "food_court"}

    with source.open("r", encoding="utf-8") as stream:
        for line in stream:
            line = line.strip()
            if not line:
                continue
            if line.startswith("\x1e"):
                line = line[1:]
            feature = json.loads(line)
            tags = feature.get("properties") or {}
            category = tags.get("amenity")
            if category not in allowed:
                continue
            name = first(tags, "name:uz", "name", "name:ru", "official_name")
            if not name:
                continue
            osm_type = first(tags, "@type")
            osm_id = tags.get("@id")
            if osm_type and osm_id is not None:
                source_id = f"{osm_type}/{osm_id}"
            else:
                source_id = str(feature.get("id") or "")
            if not source_id:
                continue
            center = center_of(feature.get("geometry"))
            if center is None:
                continue
            lon, lat = center
            if not (-180 <= lon <= 180 and -90 <= lat <= 90):
                continue

            region = first(tags, "addr:region", "addr:province", "addr:state", "is_in:state")
            district = first(tags, "addr:district", "addr:city", "addr:suburb", "addr:county")
            street = first(tags, "addr:street")
            house = first(tags, "addr:housenumber")
            address_parts = [part for part in (street, house, district, region) if part]
            address = ", ".join(address_parts) or first(tags, "addr:full")
            records[source_id] = {
                "source_id": source_id,
                "name": name[:160],
                "region": region,
                "district": district,
                "address": address[:500] if address else None,
                "latitude": round(lat, 7),
                "longitude": round(lon, 7),
                "category": category,
                "phone": first(tags, "contact:phone", "phone"),
                "website": first(tags, "contact:website", "website"),
                "source_updated_at": imported_at,
            }

    if not records:
        raise SystemExit("No named restaurant records were produced; refusing to replace the existing directory.")

    ordered = sorted(records.values(), key=lambda item: (item["name"].casefold(), item["source_id"]))
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_suffix(target.suffix + ".tmp")
    temporary.write_text(json.dumps(ordered, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
    os.replace(temporary, target)
    print(f"Prepared {len(ordered)} named restaurant/cafe/fast-food records from OpenStreetMap.")


if __name__ == "__main__":
    main()
