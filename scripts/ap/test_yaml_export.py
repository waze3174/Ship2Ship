"""Round trip of the Randomizer tab's "Export to Archipelago YAML": the C++ exporter's file, read by the apworld.

A known set of menu CVars (a ship2ship.json) goes through the exporter (combo/rando/ComboApYamlExport.h, built into
comboApYamlExportTest), the YAML it writes is loaded with the apworld's own option classes exactly as Archipelago loads
a player file, and the `open` request the world would send comborando must ask for the same settings as the CVars did.

  test_yaml_export.py --ap-root archipelago-core --exporter build/combo/comboApYamlExportTest
"""
import argparse
import importlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import types
import unittest

import yaml

SCRIPTS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS))

SLOT_NAME = "Waze-S2S"
SHIP2SHIP_VERSION = "0.3.4"
WORLD_PACKAGE = "ship2ship"
GAME_KEYS = {"oot": "oot", "mm": "mm"}

ap_root = None
exporter = None
world = None  # the apworld's package, imported with Archipelago on the path


def parse_arguments():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ap-root", type=pathlib.Path, required=True)
    parser.add_argument("--exporter", type=pathlib.Path, required=True)
    arguments, rest = parser.parse_known_args()
    return arguments.ap_root.resolve(), arguments.exporter.resolve(), rest


def load_world(root):
    """The Ship2Ship world's package: the one Archipelago loaded from custom_worlds when the apworld is installed there
    (CI), else this checkout's apworld folder, imported with Archipelago on the path."""
    os.environ["SKIP_REQUIREMENTS_UPDATE"] = "1"
    sys.path.insert(0, str(root))
    os.chdir(root)
    import Options  # noqa: F401  (Archipelago's, importable once its root is on the path)
    from worlds import AutoWorldRegister
    installed = AutoWorldRegister.world_types.get("Ship2Ship")
    if installed is not None:
        return importlib.import_module(installed.__module__)
    sys.path.insert(0, str(SCRIPTS.parent.parent / "apworld"))
    return importlib.import_module(WORLD_PACKAGE)


def put(tree, dotted, value):
    """tree["a"]["b"] = value for "a.b"."""
    *parents, leaf = dotted.split(".")
    node = tree
    for part in parents:
        node = node.setdefault(part, {})
    node[leaf] = value


def non_default_cvar(option):
    """A value of a typed option other than its default: (the CVar's number, the option's own value)."""
    if option.kind == "toggle":
        return 1 - option.default, 1 - option.default
    if option.kind == "choice":
        value = next(c.value for c in reversed(option.choices) if c.value != option.default)
        return value, value
    number = option.last if option.last != option.default else option.first
    return option.cvar_first + (number - option.first) // option.step, number


def default_starting_items(schema):
    """The list the oracle is always sent when the player says nothing: the game's own kit, in the menu's order."""
    return world.option_schema.starting_items_list(schema.starting_items.default, schema)


def export_yaml(cvars, slot=SLOT_NAME):
    with tempfile.TemporaryDirectory() as folder:
        config = pathlib.Path(folder) / "ship2ship.json"
        out = pathlib.Path(folder) / "out.yaml"
        config.write_text(json.dumps({"CVars": cvars}), encoding="utf-8")
        subprocess.run([str(exporter), "--export", str(config), slot, str(out)], check=True)
        return out.read_text(encoding="utf-8")


def options_of(player_yaml):
    """The world's options as Archipelago builds them from the YAML's block: the file's value, else the default."""
    import Options
    cls = world.options.Ship2ShipOptions
    common = set(Options.PerGameCommonOptions.type_hints)
    result = {}
    for key, option in cls.type_hints.items():
        if key in common:
            continue
        result[key] = option.from_any(player_yaml[key]) if key in player_yaml else option.from_any(option.default)
    return types.SimpleNamespace(**result)


def open_settings(player_yaml):
    """The settings of the `open` request the world makes for this YAML (Ship2ShipWorld._open_settings)."""
    stand_in = types.SimpleNamespace(options=options_of(player_yaml), player_name=SLOT_NAME)
    return world.Ship2ShipWorld._open_settings(stand_in)


class ExportTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        schema = world.option_schema.option_schema()
        cls.schema = schema
        cls.cvars = {}
        cls.expected = {"oot": {}, "mm": {"gRando.StartingItems": default_starting_items(schema)}}
        for option in schema.options:
            cvar_value, option_value = non_default_cvar(option)
            put(cls.cvars, option.cvar, cvar_value)
            cls.expected[option.game][option.cvar] = cvar_value
        put(cls.cvars, "gCombo.Rando.StartingGame", 1)
        put(cls.cvars, "gCombo.Rando.UnifiedInventory", 1)
        put(cls.cvars, "gCombo.Rando.FormLogicCredit", 1)
        put(cls.cvars, "gCombo.LostWoodsLink", 0)
        put(cls.cvars, "gCombo.Rando.TriforceHunt", 1)
        put(cls.cvars, "gCombo.Rando.TriforceRequired", 12)
        put(cls.cvars, "gCombo.Rando.TriforceTotal", 30)
        for key in ("Bows", "Hookshot", "WarpSongs", "Ocarina", "SongOfTime"):
            put(cls.cvars, f"gCombo.Rando.Shared.{key}", 1)
        for key in ("Overworld", "Mixed"):
            put(cls.cvars, f"gCombo.Rando.Entrances.MM.{key}", 1)
        put(cls.cvars, "gCombo.Rando.Entrances.Cross.Interior", 1)
        put(cls.cvars, "gCombo.Rando.Entrances.Cross.Percent", 75)
        cls.tricks = ["NoSoA", "VisCol"]
        put(cls.cvars, "gRandoSettings.EnabledTricks", ",".join(cls.tricks) + ",")
        cls.text = export_yaml(cls.cvars)
        cls.document = yaml.safe_load(cls.text)
        cls.player = cls.document[world.GAME_NAME]
        cls.request = open_settings(cls.player).to_request(1, "seed")

    def test_the_file_is_a_player_file_for_this_apworld(self):
        self.assertEqual(self.document["name"], SLOT_NAME)
        self.assertEqual(self.document["game"], "Ship2Ship")
        self.assertEqual(self.document["requires"]["version"], "0.6.8")
        self.assertEqual(str(self.document["requires"]["game"]["Ship2Ship"]), SHIP2SHIP_VERSION)
        manifest = json.loads((SCRIPTS.parent.parent / "apworld" / "ship2ship" / "archipelago.json")
                              .read_text(encoding="utf-8"))
        self.assertEqual(manifest["world_version"], SHIP2SHIP_VERSION)

    def test_every_key_it_writes_is_an_option_of_the_world(self):
        known = set(world.options.Ship2ShipOptions.type_hints)
        self.assertGreater(len(known), 300)
        self.assertEqual(set(self.player) - known, set())

    def test_the_typed_options_ask_the_oracle_for_the_menus_settings(self):
        for game in ("oot", "mm"):
            self.assertEqual(self.request["settings"][game]["settings"], self.expected[game], game)

    def test_the_cross_game_options_come_through(self):
        request = self.request
        self.assertEqual(request["startingGame"], "MM")
        self.assertEqual(request["goal"], {"type": "triforceHunt", "requiredPieces": 12, "totalPieces": 30})
        self.assertEqual(request["sharedItems"], sorted([
            "bows", "hookshot", "ocarina", "songOfTime", "minuetOfForest", "boleroOfFire", "serenadeOfWater",
            "requiemOfSpirit", "nocturneOfShadow", "preludeOfLight"]))
        self.assertTrue(request["unifiedInventory"])
        self.assertTrue(request["formLogicCredit"])
        self.assertFalse(request["lostWoodsLink"])
        mm = request["entranceSettings"]["mm"]
        self.assertEqual({key for key, on in mm.items() if on}, {"overworld", "mixed"})
        cross = request["entranceSettings"]["cross"]
        self.assertEqual({key for key, on in cross.items() if on is True}, {"interior"})
        self.assertEqual(cross["percent"], 75)
        self.assertEqual(request["settings"]["oot"]["enabledTricks"], sorted(self.tricks))

    def test_an_untouched_menu_asks_for_the_defaults(self):
        player = yaml.safe_load(export_yaml({}))[world.GAME_NAME]
        request = open_settings(player).to_request(1, "seed")
        self.assertEqual(request["settings"], {"oot": {"settings": {}, "enabledTricks": []},
                                               "mm": {"settings": {"gRando.StartingItems": default_starting_items(self.schema)}}})
        self.assertEqual(request["goal"]["type"], "bosses")
        self.assertEqual(request["startingGame"], "OOT")
        self.assertTrue(request["lostWoodsLink"])
        self.assertEqual(request["sharedItems"], [])

    def starting_items_of(self, cvars):
        player = yaml.safe_load(export_yaml(cvars))[world.GAME_NAME]
        request = open_settings(player).to_request(1, "seed")
        return player.get("mm_starting_items"), request["settings"]["mm"]["settings"]["gRando.StartingItems"]

    def test_an_emptied_starting_items_list_starts_with_nothing(self):
        for emptied in (None, []):
            written, asked = self.starting_items_of({"gRando": {"StartingItems": emptied}})
            self.assertEqual(written, {})
            self.assertEqual(asked, [])

    def test_a_custom_starting_items_list_gives_the_same_list_in_the_menus_order(self):
        names = ["RI_HOOKSHOT", "RI_PROGRESSIVE_SWORD", "RI_OCARINA", "RI_PROGRESSIVE_SWORD", "RI_MASK_DEKU"]
        written, asked = self.starting_items_of({"gRando": {"StartingItems": names}})
        self.assertEqual(written, {"RI_OCARINA": 1, "RI_HOOKSHOT": 1, "RI_PROGRESSIVE_SWORD": 2, "RI_MASK_DEKU": 1})
        self.assertEqual(sorted(asked), sorted(names))
        self.assertEqual(asked, world.option_schema.starting_items_list(written))

    def test_the_games_own_kit_and_no_list_ask_for_the_same_thing(self):
        kit = ["RI_PROGRESSIVE_SWORD", "RI_SHIELD_HERO", "RI_OCARINA", "RI_SONG_TIME"]
        written, asked = self.starting_items_of({"gRando": {"StartingItems": kit}})
        self.assertIsNone(written)
        self.assertEqual(asked, default_starting_items(self.schema))
        self.assertEqual(self.starting_items_of({})[1], asked)

    def test_a_random_starting_game_is_a_choice_archipelago_rolls(self):
        player = yaml.safe_load(export_yaml({"gCombo": {"Rando": {"StartingGame": 2}}}))[world.GAME_NAME]
        self.assertEqual(player["starting_game"], "random")
        self.assertIn(options_of(player).starting_game.from_any("random").current_key,
                      ("ocarina_of_time", "majoras_mask"))

    def test_the_slot_name_is_quoted_so_any_valid_name_loads(self):
        for name in ("Waze-S2S", "123", "yes", "a: b", "# hi", "it's", 'say "x"'):
            self.assertEqual(yaml.safe_load(export_yaml({}, name))["name"], name)

    def test_the_exporter_refuses_a_name_archipelago_would_cut_or_read_as_a_template(self):
        for name in ("12345678901234567", "", "x{y}", "100%"):
            with tempfile.TemporaryDirectory() as folder:
                out = pathlib.Path(folder) / "out.yaml"
                config = pathlib.Path(folder) / "c.json"
                config.write_text("{}", encoding="utf-8")
                done = subprocess.run([str(exporter), "--export", str(config), name, str(out)], capture_output=True)
                self.assertNotEqual(done.returncode, 0, name)
                self.assertFalse(out.exists(), name)


if __name__ == "__main__":
    ap_root, exporter, remaining = parse_arguments()
    world = load_world(ap_root)
    unittest.main(argv=[sys.argv[0], *remaining], verbosity=2)
