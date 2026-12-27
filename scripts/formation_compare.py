"""Compare local host/client VF51 files. Never print raw checksum states, names or IDs."""
from __future__ import annotations
import argparse
from collections import Counter
from itertools import groupby
import json
from pathlib import Path
from struct import Struct

HEADER, ROW = Struct("<4IQ4I"), Struct("<3I")
SECTIONS = ("", "manager", "manager_cache", "cache_object", "database_object")
# Public engine tokens for 1.15.3. No dynamic string table is needed.
FIELDS = {
    0: "entry_or_unlabelled", 0x2f60: "cache", 0x5ab: "database", 0x3f13: "dead",
    0x5df8: "dirty_theater_regions", 0x5df9: "dirty_travel_cost_regions",
    0x575e: "cached_data", 0x5a87: "cached_military_formations", 0x60eb: "armies",
    0x5a83: "fleets", 0x5db5: "exiled_formations", 0x5dad: "cached_country_to_formations",
    0x6293: "cached_country_to_default_construction_fleet",
    0x629e: "cached_country_to_ownership_transfer_fleet", 0x5dae: "cached_hq_to_formations",
    0x5786: "cached_sea_node_to_formations", 0x577f: "cached_hq_to_incoming_formations",
    0x5787: "cached_sea_node_to_incoming_formations", 0x578b: "cached_formation_to_tracking_formations",
    0x5791: "cached_hq_to_homed_formations", 0x5df7: "cached_formation_to_state_region_templates",
    0x5df6: "cached_state_region_template_to_traveling_formations", 0x5770: "cached_canal_connections",
    0x3337: "power_projection", 0x5e1e: "regular_power_projection", 0x5e1f: "conscript_power_projection",
    0x65b3: "combat_power", 0x67a3: "hull_weighted_power_projection", 0x5e9c: "blockade_strength",
    0x6320: "supply_capacity", 0x63c3: "full_supply_distance", 0x56a4: "commander",
    0x6048: "cached_ships", 0x63f5: "embarked_formations", 0x63d3: "attached_formations",
    0x63ca: "pending_embark_armies", 0x5610: "supply_network_manager", 0x631f: "wanted_supply_ships",
    0x63c2: "wanted_supply_ships_for_equilibrium", 0x63c4: "naval_supply_distance", 0x6064: "flagship",
    0x6434: "cache_flags", 0x65bf: "wanted_supply_ships_on_mission",
    0x63d7: "supply_shortage_ratio", 0x20c: "index", 0x2a4f: "progress", 0x1e8: "steps",
    0x2840: "country", 0x5d1a: "basecamp", 0x27e8: "province", 0x55db: "home_hq",
    0x631d: "supply_hub", 0xe1: "type", 0x1b: "name", 0x37a9: "ordinal_number", 0x384: "flag",
    0x56: "color", 0x5ea1: "units_name_type", 0x5b65: "active_mobilization_options",
    0x64b0: "travel_position", 0x2cf8: "organization", 0x29fb: "supply", 0x63d6: "delivered_supply",
    0x6327: "supply_priority", 0x6e4: "flags", 0x3250: "creation_date", 0x5cd6: "borrow_setting",
    0x5781: "current_location", 0x5782: "target_location", 0x64b3: "supply_path_full",
    0x5aa3: "regular_unit_types_to_upgrade", 0x5e5c: "ai_tag", 0x63d1: "transport_target",
    0x63cd: "transport_disembark_state", 0x3ba: "localizable_name", 0x57a8: "loiter_reason",
    0x5aa4: "conscript_unit_types_to_upgrade", 0x631c: "supply_ships", 0x6600: "is_recalled_for_repairs",
    0x5de5: "travel_progress", 0x57ec: "origin", 0x297e: "invasion", 0x578c: "rendezvous_behavior",
    0x6213: "last_split_date", 0x63c8: "pending_embark_fleet", 0x642d: "invalid_naval_mission_grace_period_end_date",
    0x5a8f: "default_unit_types", 0x6421: "naval_mission", 0x61e0: "low_command_limit_grace_period_end_date",
    0x5b86: "sea_presence", 0x63d4: "pending_attach", 0x63d2: "attached_to_fleet", 0x594e: "strategic_objective",
    0x63f4: "embarking_fleet",
}

def validate_parallel(events):
    # WriteMembersInParallel uses child writers. Only the manager's database
    # endpoint survives here, so require the complete surrounding VF51 structure.
    parts = [(section, list(rows)) for section,rows in groupby(events, lambda r: r[0] >> 24)]
    if [section for section,_ in parts] != [1,2,3,2,1]:
        raise ValueError("invalid parallel section order")
    start,cache_start,objects,cache,manager = (rows for _,rows in parts)
    if len(start)!=1 or len(cache_start)!=1 or cache_start[0][1]!=0:
        raise ValueError("invalid parallel section entries")
    tail = [token for _,token,_ in manager]
    if tail[:3]!=[0x2f60,0x5ab,0x3f13] or tail[3:] not in ([],[0x5df8],[0x5df9],[0x5df8,0x5df9]):
        raise ValueError("invalid parallel manager fields")
    # Manager cache writer 0x151d3c0 skips empty maps.
    cache_order = (0x575e,0x5a87,0x60eb,0x5a83,0x5db5,0x5dad,0x6293,0x629e,0x5dae,
                   0x5786,0x577f,0x5787,0x578b,0x5791,0x5df7,0x5df6,0x5770)
    optional = {0x5786,0x5787,0x578b,0x5df7,0x5df6}
    fields = [token for _,token,_ in cache]
    if fields != [t for t in cache_order if t not in optional or t in fields]:
        raise ValueError("invalid parallel manager cache fields")
    # Object writer 0x152b220 emits optional fields once, in order.
    options = (0x6064,0x631f,0x65bf,0x63c2,0x6320,0x63d7,0x63c3,0x63c4,0x6434,0x20c,0x2a4f,0x1e8)
    for _,rows in groupby(objects, lambda r: r[0]):
        fields = [token for _,token,_ in rows]
        middle = fields[7:-7]
        if (fields[:7]!=[0,0x3337,0x5e1e,0x5e1f,0x65b3,0x67a3,0x5e9c] or
                middle!=[t for t in options if t in middle] or
                (0x20c in middle)!=(0x2a4f in middle) or (0x1e8 in middle and 0x20c not in middle) or
                fields[-7:]!=[0x56a4,0x57cd,0x6048,0x63f5,0x63d3,0x63ca,0x5610]):
            raise ValueError("invalid parallel cache object fields")

def parse(data, role):
    if len(data) < HEADER.size:
        raise ValueError("short header")
    magic, side, hour, seq, gen, n, cached, db, overflow = HEADER.unpack_from(data)
    if magic != 0x31354656 or side != role or overflow or not 1 <= n <= 65536 or not 1 <= seq <= 128:
        raise ValueError("schema, role, row count, sequence or overflow")
    if HEADER.size+n*ROW.size != len(data):
        raise ValueError("incomplete payload")
    events = list(ROW.iter_unpack(data[HEADER.size:]))
    seen = Counter()
    labelled = Counter()
    for key, token, _ in events:
        kind, index = key >> 24, key & 0xffffff
        if kind not in range(1,5) or not (token == 0 or 0x1b <= token <= 0x6fff):
            raise ValueError("invalid section or token")
        if token:
            labelled[kind] += 1
        elif kind >= 3:
            seen[kind] += 1
        if index != seen[kind]:
            raise ValueError("invalid object ordinal")
    if (seen[3],seen[4]) != (cached,db) or events[0][:2] != (1<<24,0) or events[-1][0] != 1<<24:
        raise ValueError("missing section endpoints")
    if not db:
        validate_parallel(events)
    elif not cached or not all(labelled[k] for k in range(1,5)):
        raise ValueError("require both cache and database with field markers")
    return (hour,seq,gen,cached,db),events

REGION = Struct("<iI")

def read_regions(folder, role, frame, events):
    hour, seq, gen, cached, db = frame
    path = folder / f"regions-{role}-{seq:04d}.bin"
    if path.is_symlink():
        raise ValueError("invalid region capture")
    if not path.exists():
        return None
    if path.stat().st_size > HEADER.size + 4096 * REGION.size:
        raise ValueError("oversized region capture")
    raw = path.read_bytes()
    if len(raw) < HEADER.size:
        raise ValueError("short region capture")
    magic, side, h, s, g, n, c, d, error = HEADER.unpack_from(raw)
    if (magic, side, h, s, g, c, d) != (0x31355256, role, hour, seq, gen, cached, db):
        raise ValueError("mismatched region capture")
    emitted = any((key, token) == (1 << 24, 0x5df9) for key, token, _ in events)
    if error or emitted != bool(n) or len(raw) != HEADER.size + n * REGION.size:
        raise ValueError("incomplete region capture")
    return list(REGION.iter_unpack(raw[HEADER.size:]))

def compare_regions(a, b):
    if a is None or b is None:
        return dict(status="missing")
    same = Counter(a) == Counter(b)
    if len(a) != len(b):
        status = "count"
    elif a == b:
        status = "same"
    elif same:
        status = "order"
    elif set(a) == set(b):
        status = "multiplicity"
    else:
        status = "members"
    return dict(status=status, host_count=len(a), client_count=len(b),
                same_order=a == b, same_multiset=same, same_set=set(a) == set(b),
                same_rank_order=[r for r, _ in a] == [r for r, _ in b],
                same_key_order=[k for _, k in a] == [k for _, k in b],
                first_different=next((i for i,(x,y) in enumerate(zip(a,b), 1) if x != y),
                                     None if a == b else min(len(a),len(b)) + 1))

def files(folder,role,generation=None):
    result = {}
    for p in sorted(folder.glob(f"formation-{role}-*.bin")):
        if p.is_symlink() or p.stat().st_size > HEADER.size+65536*ROW.size:
            raise ValueError("invalid capture file")
        hdr,_ = parse(p.read_bytes(),role)
        if generation is not None and hdr[2]!=generation:
            continue
        key = hdr[0]
        if key in result:
            raise ValueError("duplicate hour; separate sessions or repeated same-hour checks")
        result[key]=(p,hdr)
    if not result or len({h[2] for _,h in result.values()})!=1:
        raise ValueError("empty capture or mixed generations")
    return result

def describe(row):
    if row is None:return None
    key,token,_=row
    return dict(section=SECTIONS[key>>24],ordinal=key&0xffffff,token=hex(token),
                field=FIELDS.get(token,"unmapped"))

def compare(host,client,host_generation=None,client_generation=None):
    left,right = files(host,2,host_generation),files(client,1,client_generation)
    common = sorted(left.keys() & right.keys())
    if not common: raise ValueError("no common logic hour")
    coverage = {bool(header[4]) for side in (left,right) for _,header in side.values()}
    if len(coverage)!=1: raise ValueError("incompatible database coverage")
    scope = "cache and database objects" if True in coverage else "cache objects and aggregate database only"
    out=dict(scope=scope,aligned_hours=len(common),host_only_hours=sorted(left.keys()-right.keys()),
             client_only_hours=sorted(right.keys()-left.keys()),equal_prefix=0,first_observed=None)
    for hour in common:
        (hl,a),(hr,b)=(parse(x[hour][0].read_bytes(),r) for x,r in [(left,2),(right,1)])
        if hl!=left[hour][1] or hr!=right[hour][1]: raise ValueError("capture changed")
        if a==b:
            out["equal_prefix"]+=1
            continue
        index=next((i for i,(x,y) in enumerate(zip(a,b)) if x!=y),min(len(a),len(b)))
        x=a[index] if index<len(a) else None
        y=b[index] if index<len(b) else None
        cause="length" if x is None or y is None else ("order_or_presence" if x[:2]!=y[:2] else "endpoint")
        out["first_observed"]=dict(logic_hour=hour, row=index+1, difference=cause,
            host=describe(x),client=describe(y),host_counts=hl[3:],client_counts=hr[3:])
        break
    # The first diverging VF51 sample, or the last aligned sample if all match.
    ra, rb = read_regions(host, 2, hl, a), read_regions(client, 1, hr, b)
    if ra is not None or rb is not None:
        out["regions"] = dict(logic_hour=hour, **compare_regions(ra, rb))
    return out

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host",type=Path)
    parser.add_argument("client",type=Path)
    parser.add_argument("--host-generation",type=int)
    parser.add_argument("--client-generation",type=int)
    args=parser.parse_args()
    try:
        print(json.dumps(compare(args.host,args.client,args.host_generation,args.client_generation),indent=2))
    except (OSError,ValueError) as exc:
        parser.error(str(exc) if isinstance(exc,ValueError) else "unreadable local capture")
