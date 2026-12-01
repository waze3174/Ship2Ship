"""Keep the typed options of the Ship2Ship apworld in step with the games' own option definitions.

`comborando --ap-options-schema <file>` dumps the shape of every randomizer setting of both games: for Ocarina of Time
the option table (CVar, name key, value texts, default) with the menu's groups and the logic tricks, and for Majora's
Mask the option table with the menu's names and ranges (mm/2s2h/Rando/StaticData/OptionSchema.cpp). This script turns
that dump and Ship2Ship's English language file (soh/assets/custom/lang/en_US.json, which holds OoT's names and
descriptions) into apworld/ship2ship/data/options_schema.json, which the apworld builds its options from, and into
apworld/ship2ship/docs/tricks_en.md, the list of trick name tags a player picks from for `oot_tricks`, and
apworld/ship2ship/docs/starting_items_en.md, the items `mm_starting_items` takes. Majora's Mask's starting items are a
list in the game's config, outside its option table: the dump carries the default kit and every item the menu offers,
and the apworld makes it one counter option.

A setting is a toggle when its values are exactly Off and On, a range when its values are the numbers of an arithmetic
sequence, and a choice otherwise. Ship2Ship's own goal, Archipelago's own options and settings the oracle cannot honor
are left out and listed under "notTyped" with the reason.

  update_options_schema.py --comborando ./comborando --check     fail on a stale schema (CI)
  update_options_schema.py --comborando ./comborando --write     regenerate it
  update_options_schema.py --dump options.json --check           the same from a dump made earlier

comborando loads the game libraries from the working folder, so run it from one (--cwd).
"""
import argparse
import json
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
DEFAULT_OUT = ROOT / "apworld" / "ship2ship" / "data" / "options_schema.json"
DEFAULT_LANG = ROOT / "soh" / "assets" / "custom" / "lang" / "en_US.json"
DEFAULT_TRICKS_DOC = ROOT / "apworld" / "ship2ship" / "docs" / "tricks_en.md"
DEFAULT_STARTING_ITEMS_DOC = ROOT / "apworld" / "ship2ship" / "docs" / "starting_items_en.md"
SCHEMA_VERSION = 1
DUMP_VERSION = 1

OOT, MM = "oot", "mm"
KEY_PREFIX = {OOT: "oot_", MM: "mm_"}
CVAR_PREFIX = {OOT: "gRandoSettings.", MM: "gRando.Options.RO_"}
GAME_LABEL = {OOT: "OoT", MM: "MM"}
KIND_TOGGLE, KIND_CHOICE, KIND_RANGE = "toggle", "choice", "range"
OFF_ON = ("off", "on")
MIN_RANGE_VALUES = 3  # two numbers are a choice
OTHER_GROUP = "Other"

# Settings Ship2Ship sets itself, so a player's value would be overwritten before the generator reads it: the win
# condition and the Triforce Hunt belong to the goal option (settings.cpp, FinalizeSettings, COMBO_BUILD).
GOAL_REASON = "the Ship2Ship goal option decides the win condition and the Triforce Hunt"
COMBO_OWNED = {
    OOT: {cvar: GOAL_REASON for cvar in (
        "gRandoSettings.ShuffleWincon", "gRandoSettings.WinconRewardOptions", "gRandoSettings.WinconStoneCount",
        "gRandoSettings.WinconMedallionCount", "gRandoSettings.WinconRewardCount",
        "gRandoSettings.WinconDungeonCount", "gRandoSettings.WinconTokenCount", "gRandoSettings.WinconTriforceCount",
        "gRandoSettings.TriforceHuntTotalPieces", "gRandoSettings.TriforceHuntPiecesLocation")},
    MM: {},
}
# Settings the oracle refuses or the apworld cannot use.
UNSUPPORTED = {
    OOT: {"gRandoSettings.NoLogic": "OoT No Logic is not supported with Archipelago"},
    MM: {},
}
# Lists the game keeps outside its option table: no Archipelago option type holds them, and the oracle takes whole
# numbers or text only.
LIST_REASON = "a list: no Archipelago option holds it, and the oracle takes whole numbers or text"
LIST_SETTINGS = {
    OOT: ("gRandoSettings.ExcludedLocations",),
    MM: ("gRando.ExcludedChecks", "gRando.SariaPriority", "gRando.AdditionalItems"),
}


# ---- names ----

def snake_case(text):
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])", "_", text).lower()


def key_of(game, cvar):
    if not cvar.startswith(CVAR_PREFIX[game]):
        raise ValueError(f"{cvar} does not start with {CVAR_PREFIX[game]}")
    return KEY_PREFIX[game] + snake_case(cvar[len(CVAR_PREFIX[game]):])


def ap_safe_name(text, taken):
    """A name usable in a YAML and as an Archipelago option name: lower case letters, digits and underscores, never
    "random" or a bare number, never one this option already uses."""
    name = re.sub(r"[^a-z0-9]+", "_", re.sub(r"['’]", "", text.lower())).strip("_") or "value"
    if name == "random":
        name = "random_value"
    if name.isdigit():
        name = f"value_{name}"  # a bare number in a YAML is a value's number, not its name
    candidate, number = name, 1
    while candidate in taken:
        number += 1
        candidate = f"{name}_{number}"
    return candidate


def text_of(value):
    return "".join(value) if isinstance(value, list) else value


def lang_entry(lang, name_key):
    """(name, description) of a "randomizer.settings.x.name" key from the language file."""
    path = name_key.split(".")[:-1]
    node = lang
    for step in path:
        node = node[step]
    return text_of(node["name"]).strip(), text_of(node.get("description", "")).strip()


# ---- values ----

NUMBER = re.compile(r"^(?P<before>\D*?)(?P<number>-?\d+)(?P<after>\D*)$")


def numeric_sequence(texts):
    """(first, step) when every text is the same words around a number and the numbers climb in equal steps."""
    if len(texts) < MIN_RANGE_VALUES:
        return None
    parts = [NUMBER.match(text) for text in texts]
    if not all(parts):
        return None
    if len({(p["before"], p["after"]) for p in parts}) != 1:
        return None
    numbers = [int(p["number"]) for p in parts]
    step = numbers[1] - numbers[0]
    if step <= 0 or any(b - a != step for a, b in zip(numbers, numbers[1:])):
        return None
    return numbers[0], step


def is_off_on(texts):
    return tuple(text.lower() for text in texts) == OFF_ON


def classify(entry):
    """The typed shape of one setting from its value texts and default: toggle, range or choice."""
    values = entry["values"]
    if is_off_on(values) and entry["default"] in (0, 1):
        return {"kind": KIND_TOGGLE, "default": entry["default"]}
    sequence = numeric_sequence(values)
    if sequence:
        first, step = sequence
        return {"kind": KIND_RANGE, "default": first + entry["default"] * step,
                "range": {"first": first, "last": first + (len(values) - 1) * step, "step": step, "cvarFirst": 0}}
    taken = set()
    choices = []
    for value, label in enumerate(values):
        name = ap_safe_name(label, taken)
        taken.add(name)
        choices.append({"name": name, "label": label, "value": value})
    return {"kind": KIND_CHOICE, "default": entry["default"], "choices": choices}


def classify_mm(entry):
    kind = entry["kind"]
    if kind == KIND_TOGGLE:
        return {"kind": KIND_TOGGLE, "default": entry["default"]}
    if kind == KIND_RANGE:
        return {"kind": KIND_RANGE, "default": entry["default"],
                "range": {"first": entry["min"], "last": entry["max"], "step": 1, "cvarFirst": entry["min"]}}
    taken = set()
    choices = []
    for value in entry["values"]:
        name = ap_safe_name(value["name"], taken)
        taken.add(name)
        choices.append({"name": name, "label": value["name"], "value": value["value"]})
    return {"kind": KIND_CHOICE, "default": entry["default"], "choices": choices}


# ---- groups ----

def group_index(groups):
    """{group name: group} for the menu's groups; an unnamed group is not in the dump."""
    return {group["name"]: group for group in groups}


def members(groups, name):
    """Every setting a group lists, its subgroups' included."""
    group = groups[name]
    found = list(group["options"])
    for sub in group["subGroups"]:
        found.extend(members(groups, sub))
    return found


# Where each OoT setting is shown, in the order the menu's groups are tried: the first group that lists a setting names
# its section.
OOT_GROUP_ORDER = (
    "Item Pool Settings", "Logic", "Win Condition", "Area Access", "Entrances", "Dungeon Items", "Master Quest",
    "Keyrings", "Shuffle Items", "Shuffle Shops & Merchants", "Additional Items", "Hints", "Traps", "Static Hints",
    "Open Settings", "World Settings", "Starting Inventory", "Timesaver Settings", "Miscellaneous Settings",
    "Shuffle Settings", "Shuffle Dungeon Items", "Logic Options", "Shuffle Dungeon Quest")


def oot_group_lookup(groups):
    index = group_index(groups)
    lookup = {}
    for name in OOT_GROUP_ORDER:
        if name not in index:
            continue
        for sub in [None, *index[name]["subGroups"]]:
            source = index[name]["options"] if sub is None else members(index, sub)
            label = name if sub is None else f"{name}: {sub}"
            for cvar in source:
                lookup.setdefault(cvar, label)
    return lookup


def group_label(game, section):
    return f"{GAME_LABEL[game]}: {section}"


# ---- the schema ----

def oot_options(dump, lang):
    lookup = oot_group_lookup(dump["groups"])
    typed, not_typed = [], []
    for entry in dump["options"]:
        cvar = entry["cvar"]
        reason = COMBO_OWNED[OOT].get(cvar) or UNSUPPORTED[OOT].get(cvar)
        if reason:
            not_typed.append({"setting": cvar, "reason": reason})
            continue
        name, description = lang_entry(lang, entry["nameKey"])
        typed.append({"key": key_of(OOT, cvar), "cvar": cvar, "name": name, "description": description,
                      "group": group_label(OOT, lookup.get(cvar, OTHER_GROUP)), **classify(entry)})
    return typed, not_typed


def mm_options(dump):
    typed, not_typed = [], []
    for entry in dump["options"]:
        cvar = entry["cvar"]
        reason = COMBO_OWNED[MM].get(cvar) or UNSUPPORTED[MM].get(cvar)
        if entry["comboOwned"]:
            reason = GOAL_REASON
        if reason:
            not_typed.append({"setting": cvar, "reason": reason})
            continue
        typed.append({"key": key_of(MM, cvar), "cvar": cvar, "name": entry["name"],
                      "description": entry["description"], "group": group_label(MM, entry["section"]),
                      **classify_mm(entry)})
    return typed, not_typed


def tricks_of(dump, lang):
    tricks = []
    for entry in dump["tricks"]:
        name, description = lang_entry(lang, entry["nameKey"])
        tricks.append({"tag": entry["tag"], "name": name, "description": description, "area": entry["area"],
                       "quest": entry["quest"], "difficulty": entry["difficulty"]})
    return tricks


def starting_items_of(dump):
    """{default: [item, ...], items: [...]}: the kit in the order the game lists it (a seed's hash depends on that order),
    and every item the menu offers in its order."""
    return {"default": list(dump["default"]),
            "items": [{"key": i["name"], "label": i["label"], "category": i["category"], "max": i["max"]}
                      for i in dump["items"]]}


def list_settings(game):
    return [{"setting": setting, "reason": LIST_REASON} for setting in LIST_SETTINGS[game]]


def build_schema(dump, lang):
    oot, oot_skipped = oot_options(dump["oot"], lang)
    mm, mm_skipped = mm_options(dump["mm"])
    return {
        "version": SCHEMA_VERSION,
        OOT: {"options": oot, "tricks": tricks_of(dump["oot"], lang),
              "notTyped": sorted(oot_skipped, key=lambda e: e["setting"]) + list_settings(OOT)},
        MM: {"options": mm, "notTyped": sorted(mm_skipped, key=lambda e: e["setting"]) + list_settings(MM),
             "startingItems": starting_items_of(dump["mm"]["startingItems"])},
    }


def tricks_reference(schema):
    """The Markdown table of every trick: the name tag `oot_tricks` takes, what the game calls it and where it applies."""
    rows = ["| Name tag | Trick | Area | Quest | Difficulty |", "| --- | --- | --- | --- | --- |"]
    for trick in schema[OOT]["tricks"]:
        cells = [f"`{trick['tag']}`", trick["name"], trick["area"], trick["quest"], ", ".join(trick["difficulty"])]
        rows.append("| " + " | ".join(cell.replace("|", "\\|") for cell in cells) + " |")
    intro = ("# Ocarina of Time logic tricks\n\n"
             "Name the tricks the logic may use in `oot_tricks`, by the name tag in the first column. This list is "
             "written from the game's own trick table by `scripts/ap/update_options_schema.py`.\n\n")
    return intro + "\n".join(rows) + "\n"


def starting_items_reference(schema):
    """The Markdown table of every item `mm_starting_items` takes."""
    items = schema[MM]["startingItems"]
    rows = ["| Item | Name in the game | Kind | Most |", "| --- | --- | --- | --- |"]
    for item in items["items"]:
        rows.append(f"| `{item['key']}` | {item['label']} | {item['category']} | {item['max']} |")
    counts = {}
    for name in items["default"]:
        counts[name] = counts.get(name, 0) + 1
    kit = ", ".join(f"`{name}`" + (f" x{count}" if count > 1 else "") for name, count in counts.items())
    intro = ("# Majora's Mask starting items\n\n"
             "`mm_starting_items` is a list of `item: how many`. Name an item by its first column. Leaving the option out "
             f"starts with the game's own kit ({kit}); an empty list (`{{}}`) starts with nothing. This list is written "
             "from the game's own menu by `scripts/ap/update_options_schema.py`.\n\n")
    return intro + "\n".join(rows) + "\n"


def problems_of(schema):
    problems = []
    keys = [option["key"] for game in (OOT, MM) for option in schema[game]["options"]]
    for key in {k for k in keys if keys.count(k) > 1}:
        problems.append(f"the option key {key} is used twice")
    cvars = [option["cvar"] for game in (OOT, MM) for option in schema[game]["options"]]
    for cvar in {c for c in cvars if cvars.count(c) > 1}:
        problems.append(f"the setting {cvar} is listed twice")
    return problems


# ---- files ----

def dump_options(comborando, cwd):
    with tempfile.TemporaryDirectory() as tmp:
        out = pathlib.Path(tmp) / "options.json"
        subprocess.run([comborando, "--ap-options-schema", str(out)], cwd=cwd, check=True)
        return json.loads(out.read_text(encoding="utf-8"))


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=1, sort_keys=True) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--comborando")
    source.add_argument("--dump", type=pathlib.Path)
    parser.add_argument("--cwd", default=".")
    parser.add_argument("--lang", type=pathlib.Path, default=DEFAULT_LANG)
    parser.add_argument("--out", type=pathlib.Path, default=DEFAULT_OUT)
    parser.add_argument("--tricks-doc", type=pathlib.Path, default=DEFAULT_TRICKS_DOC)
    parser.add_argument("--starting-items-doc", type=pathlib.Path, default=DEFAULT_STARTING_ITEMS_DOC)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", action="store_true")
    mode.add_argument("--write", action="store_true")
    args = parser.parse_args()

    dump = json.loads(args.dump.read_text(encoding="utf-8")) if args.dump else dump_options(args.comborando, args.cwd)
    if dump.get("version") != DUMP_VERSION:
        sys.exit(f"comborando wrote option schema version {dump.get('version')}, this script reads {DUMP_VERSION}")
    lang = json.loads(args.lang.read_text(encoding="utf-8"))
    schema = build_schema(dump, lang)
    problems = problems_of(schema)
    counts = f"{len(schema[OOT]['options'])} OoT, {len(schema[MM]['options'])} MM options, {len(schema[OOT]['tricks'])} tricks"
    if args.write:
        if problems:
            sys.exit("; ".join(problems))
        write_json(args.out, schema)
        args.tricks_doc.write_text(tricks_reference(schema), encoding="utf-8", newline="\n")
        args.starting_items_doc.write_text(starting_items_reference(schema), encoding="utf-8", newline="\n")
        print(f"{args.out} and {args.tricks_doc.name} written: {counts}")
        return
    if not args.out.exists() or json.loads(args.out.read_text(encoding="utf-8")) != schema:
        problems.append(f"{args.out.name} is stale. Run update_options_schema.py --write and commit it.")
    if not args.tricks_doc.exists() or args.tricks_doc.read_text(encoding="utf-8") != tricks_reference(schema):
        problems.append(f"{args.tricks_doc.name} is stale. Run update_options_schema.py --write and commit it.")
    if (not args.starting_items_doc.exists() or
            args.starting_items_doc.read_text(encoding="utf-8") != starting_items_reference(schema)):
        problems.append(f"{args.starting_items_doc.name} is stale. Run update_options_schema.py --write and commit it.")
    if problems:
        sys.exit("\n".join(problems))
    print(f"{args.out.name} is current: {counts}")


if __name__ == "__main__":
    main()
