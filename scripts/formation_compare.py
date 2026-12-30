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

MAX_FRAMES = 129  # 128 regular captures plus one explicitly targeted late hour.

def parse(data, role):
    if len(data) < HEADER.size:
        raise ValueError("short header")
    magic, side, hour, seq, gen, n, cached, db, overflow = HEADER.unpack_from(data)
    if magic != 0x31354656 or side != role or overflow or not 1 <= n <= 65536 or not 1 <= seq <= MAX_FRAMES:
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
TICK = Struct("<Q8I")
WITNESS = Struct("<Q8I3Q")
POP_BLOCK = Struct("<II")
OBJECTS = Struct("<4IQ4IQ")
# 1.15.3 CPop writer (0xe6ed60), excluding nested fields.
POP_FIELD_ORDER = (0xe1, 0x2fd5, 0x573a, 0x2819, 0x5afb, 0x5f73, 0x27dd, 0x330b, 0x27e3,
                   0x4f4a, 0x4f4b, 0x573b, 0x4f4d, 0x5459, 0x545b, 0x5556, 0x5559, 0x5368,
                   0x4eed, 0x5d65, 0x535f, 0x5360, 0x5af2)

def object_frames(folder, role, generation, frames):
    paths = sorted(folder.glob(f"objects-{role}-*.bin"))
    if len(paths) not in (0,1,3):
        raise ValueError("ambiguous population object trace")
    captures = [object_frame(p,role,generation,frames,len(paths)==3) for p in paths]
    if len({key[0] for key,_ in captures})>1:
        raise ValueError("mixed population object hours")
    return captures

def object_frame(path, role, generation, frames, multiple):
    if path.is_symlink() or not path.is_file():
        raise ValueError("invalid population object file")
    with path.open("rb") as f:
        data = f.read(OBJECTS.size + 32768*ROW.size + 1)
    if len(data) < OBJECTS.size:
        raise ValueError("short population object trace")
    magic, side, hour, seq, gen, n, block, end, error, identity = OBJECTS.unpack_from(data)
    suffix = f"-{block:04d}" if multiple else ""
    if (magic != 0x314f5056 or side != role or gen != generation or error or
            not 0 < n <= 32768 or len(data) != OBJECTS.size + n*ROW.size or
            path.name != f"objects-{role}-{seq:04d}{suffix}.bin" or hour not in frames or
            seq != frames[hour][2] or block >= len(frames[hour][1]) or frames[hour][1][block] != (1, end)):
        raise ValueError("object trace does not match population frame")
    rows = list(ROW.iter_unpack(data[OBJECTS.size:]))
    if rows[-1][2] != end:
        raise ValueError("object trace endpoint mismatch")
    last = -1
    for slot, group in groupby(rows, lambda r:r[0]):
        tokens = [r[1] for r in group]
        fields = tokens[1:-1]
        live = (tokens[0] == 0 and tokens[-1] == 2 and {0x5afb, 0x4eed, 0x5d65, 0x5af2} <= set(fields)
                and fields == [t for t in POP_FIELD_ORDER if t in fields])
        if not last < slot < 1024 or not (live or tokens == [1, 2]):
            raise ValueError("invalid population object sequence")
        last = slot
    return (hour, block, identity), rows

def pop_frames(folder, role, generation):
    frames = {}
    for seq, path in enumerate(sorted(folder.glob(f"pops-{role}-*.bin")), 1):
        if (path.name != f"pops-{role}-{seq:04d}.bin" or path.is_symlink() or
                not path.is_file() or seq > MAX_FRAMES):
            raise ValueError("missing or invalid population frame")
        with path.open("rb") as f:
            data = f.read(HEADER.size + 4096*POP_BLOCK.size + 1)
        if len(data) < HEADER.size:
            raise ValueError("short population header")
        magic, side, hour, index, gen, n, endpoint, parallel, error = HEADER.unpack_from(data)
        if (magic != 0x31505056 or side != role or index != seq or not hour or hour % 6 or not gen
                or not 0 < n <= 4096 or parallel != 1 or error or len(data) != HEADER.size + n*8):
            raise ValueError("incomplete population capture")
        rows = list(POP_BLOCK.iter_unpack(data[HEADER.size:]))
        if any(present not in (0, 1) or (not present and code) for present, code in rows):
            raise ValueError("invalid population block")
        if gen == generation:
            if frames and hour <= next(reversed(frames)):
                raise ValueError("population clock out of order")
            frames[hour] = endpoint, rows, seq
    if not frames and any(folder.glob(f"pops-{role}-*.bin")):
        raise ValueError("wrong population generation")
    return frames

def compare_pops(host, client, host_generation, client_generation, expected_hours, through=None):
    a, b = pop_frames(host, 2, host_generation), pop_frames(client, 1, client_generation)
    if through is not None:
        a,b = ({h:v for h,v in frames.items() if h<=through} for frames in (a,b))
    if not a and not b:
        if any(any(folder.glob("objects-*.bin")) for folder in (host, client)):
            raise ValueError("missing parent population capture")
        return None
    if a.keys() != b.keys() or a.keys() != expected_hours:
        raise ValueError("unaligned population clocks")
    out = dict(aligned_hours=len(a), equal_prefix=0, first_observed=None)
    for hour, (left, x, _) in a.items():
        right, y, _ = b[hour]
        if left != right or x != y:
            # A changed aggregate with equal blocks may come from outside the database.
            changed = [i for i in range(max(len(x), len(y)))
                       if i >= len(x) or i >= len(y) or x[i] != y[i]]
            out["first_observed"] = dict(logic_hour=hour, blocks=changed, category_differs=left != right)
            break
        out["equal_prefix"] += 1
    left = object_frames(host, 2, host_generation, a)
    right = object_frames(client, 1, client_generation, b)
    if [k[:2] for k,_ in left] != [k[:2] for k,_ in right]:
        raise ValueError("unmatched population selection")
    objects = []
    for host_object,client_object in zip(left,right):
        hour, block, _ = host_object[0]
        x, y = host_object[1], client_object[1]
        detail = dict(logic_hour=hour, block=block)
        objects.append(detail)
        if (host_object[0] != client_object[0] or
                [r[:2] for r in x if r[1] < 2] != [r[:2] for r in y if r[1] < 2]):
            if len(left)==1:
                raise ValueError("unmatched population slot or key")
            detail["blocked"] = "identity"
            continue
        for (slot, token, value), other in zip(x, y):
            # Endpoints are cumulative. Stop comparing when optional fields diverge.
            if (slot, token) != other[:2]:
                detail["shape_mismatch"] = dict(slot=slot, host_token=hex(token), client_token=hex(other[1]))
                if "slot" not in detail:
                    detail.update(slot=slot, boundary="order_or_presence")
                break
            if "slot" not in detail and value != other[2]:
                detail["slot"] = slot
                if token < 3:
                    detail["boundary"] = ("key", "none", "end")[token]
                else:
                    detail["field"] = hex(token)
        if "slot" not in detail:
            detail["equal"] = True
    if objects:
        if len(objects)==1:
            out["object"] = objects[0]
        else:
            out["objects"] = objects
    return out

def tick_rows(folder, role, generation):
    result = {}
    seq = 0
    last = None
    for path in sorted(folder.glob("tick-counts-*.bin")):
        if path.name != f"tick-counts-{seq:04d}.bin" or path.is_symlink() or not path.is_file():
            raise ValueError("missing or invalid tick chunk")
        with path.open("rb") as f:
            limit = (4096 - seq) * TICK.size
            data = f.read(limit + 1)
        if not data or len(data) > limit or len(data) % TICK.size:
            raise ValueError("invalid tick chunk length")
        for gen, hour, side, tick, *values, index in TICK.iter_unpack(data):
            if index != seq or role != side or not gen or not hour or hour % 6:
                raise ValueError("invalid tick sequence, role or clock")
            seq += 1
            if gen != generation:
                continue
            if last and (hour != last[0]+6 or tick != last[1]+1):
                raise ValueError("non-contiguous tick capture")
            result[hour] = (tick, values)
            last = hour, tick
    if seq and not result:
        raise ValueError("missing tick generation")
    return result

def witness_rows(folder, role, generation, ticks, first_window=False):
    rows = []
    boundaries = []
    for p in sorted(folder.glob("pop-witness-*.bin")):
        if p.name != f"pop-witness-{len(rows):04d}.bin" or p.is_symlink() or not p.is_file():
            raise ValueError("invalid population witness chunk")
        limit = (78-len(rows))*WITNESS.size
        with p.open("rb") as f:
            data = f.read(limit+1)
        if not data or len(data)>limit or len(data)%WITNESS.size:
            raise ValueError("invalid population witness length")
        for gen, side, hour, block, seq, error, live, tomb, empty, *digests in WITNESS.iter_unpack(data):
            if (gen != generation or side != role or hour not in ticks or hour > 0x7fffffff or block >= 4096 or
                    seq != len(rows) or error or live+tomb+empty != 1024):
                raise ValueError("invalid population witness record")
            rows.append((hour, block, (live,tomb,empty), *digests))
        boundaries.append(len(rows))
    if not rows and not first_window:
        return rows
    if len(rows) not in ((39,78) if first_window else (26,78)):
        raise ValueError("incomplete population witness")
    width = 1 if len(rows)==26 else 3
    blocks = [r[1] for r in rows[:width]]
    if blocks != sorted(set(blocks)) or any(i%width for i in boundaries):
        raise ValueError("invalid population witness group")
    for seq,(hour,block,*_) in enumerate(rows):
        step, index = divmod(seq,width)
        if (block != blocks[index] or hour != rows[step*width][0] or
                (step==13 and hour<=rows[12*width][0]) or
                (step%13 and hour!=rows[(step-1)*width][0]+6)):
            raise ValueError("invalid population witness order")
    return rows[:39] if first_window else rows

def compare_witness(a, b):
    if len(a)!=len(b) or any(x[:2]!=y[:2] for x,y in zip(a,b)):
        raise ValueError("unaligned population witness")
    if len(a) in (39,78):
        blocks = [compare_witness(a[i::3],b[i::3]) for i in range(3)]
        first = min((w["first_observed"]["logic_hour"] for block in blocks for w in block["windows"]
                     if w["first_observed"]),default=None)
        return dict(blocks=blocks, first_window_only=len(a)==39, first_observed_hour=first)
    names = ("counts", "slots", "ordered_attributes", "attribute_multiset")
    windows = []
    for start in range(0,len(a),13):
        first = None
        for i in range(start,start+13):
            differences = [k for k,x,y in zip(names,a[i][2:],b[i][2:]) if x!=y]
            if differences:
                first = dict(logic_hour=a[i][0], previous_equal_hour=a[i-1][0] if i>start else None,
                             differences=differences)
                break
        windows.append(dict(start=a[start][0], end=a[start+12][0], first_observed=first))
    return dict(block=a[0][1], windows=windows)

def _compare_counts(a, b):
    if not a and not b:
        return None
    common = sorted(a.keys() & b.keys())
    if not common or any(a[h][0] != b[h][0] for h in common):
        raise ValueError("missing or misaligned tick capture")
    fields = ("command", "seed_count", "fully_executed_commands", "fully_executed_non_ai_commands")
    out = dict(aligned_ticks=len(common), first_hour=common[0], last_hour=common[-1],
               equal_prefix=0, first_observed=None)
    for h in common:
        delta = {k:y-x for k,x,y in zip(fields,a[h][1],b[h][1]) if x != y}
        if delta:
            out["first_observed"] = dict(logic_hour=h, tick=a[h][0], client_minus_host=delta)
            break
        out["equal_prefix"] += 1
    return out

def compare_tick_counts(host, client, host_generation, client_generation):
    # An early OOS can stop the run before the second population window.
    return _compare_counts(tick_rows(host, 2, host_generation), tick_rows(client, 1, client_generation))

def compare_ticks(host, client, host_generation, client_generation, first_window=False):
    a, b = tick_rows(host, 2, host_generation), tick_rows(client, 1, client_generation)
    x = witness_rows(host,2,host_generation,a,first_window)
    y = witness_rows(client,1,client_generation,b,first_window)
    out = _compare_counts(a, b)
    if x or y:
        out["pop_witness"] = compare_witness(x,y)
    if len(x)>26:
        detail = out["pop_witness"]
        h = detail["first_observed_hour"]
        first = out["first_observed"]
        detail["before_counter_difference"] = h < first["logic_hour"] if first and h else None
    return out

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

def compare(host,client,host_generation=None,client_generation=None,*,first_window=False):
    left,right = files(host,2,host_generation),files(client,1,client_generation)
    hg, cg = next(iter(left.values()))[1][2], next(iter(right.values()))[1][2]
    ticks = compare_ticks(host,client,hg,cg,first_window)
    through = None
    if first_window:
        through = ticks["pop_witness"]["blocks"][0]["windows"][0]["end"]
        left,right = ({h:v for h,v in frames.items() if h<=through} for frames in (left,right))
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
    if ticks is not None:
        out["tick_counts"] = ticks
    pops = compare_pops(host, client, hg, cg, left.keys() | right.keys(), through)
    if pops is not None:
        out["pops"] = pops
        if ticks and pops["first_observed"]:
            h = pops["first_observed"]["logic_hour"]
            first = ticks["first_observed"]
            covered = ticks["first_hour"] <= h <= ticks["last_hour"]
            pops["before_counter_difference"] = h < first["logic_hour"] if first and covered else None
    return out

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host",type=Path)
    parser.add_argument("client",type=Path)
    parser.add_argument("--host-generation",type=int)
    parser.add_argument("--client-generation",type=int)
    parser.add_argument("--first-window",action="store_true",
                        help="Compare only the first 39 three-block samples and frames through their end")
    args=parser.parse_args()
    try:
        print(json.dumps(compare(args.host,args.client,args.host_generation,args.client_generation,
                                 first_window=args.first_window),indent=2))
    except (OSError,ValueError) as exc:
        parser.error(str(exc) if isinstance(exc,ValueError) else "unreadable local capture")
