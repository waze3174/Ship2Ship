"""Tests of the apworld's typed options that need Archipelago's own Options.py (the unit tests in test_apworld.py do not).

Archipelago's options creator (OptionsCreator.py) shows an option by its class: a Range, Toggle, Choice, free text or a
set, list or counter that names its valid keys; anything else (an OptionDict) falls into "This option isn't supported by
the option creator". Kivy is needed to draw it, so these tests walk the same type checks without the GUI and fail when
Archipelago's own checks change.

  test_apworld_options.py --ap-root archipelago-core
"""
import argparse
import importlib
import os
import pathlib
import re
import sys
import unittest

SCRIPTS = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS))
from world_modules import load_world_package  # noqa: E402

CREATOR_FILE = "OptionsCreator.py"
# The order of the creator's type checks, and the types it draws as a set, list or counter.
CREATOR_CHECKS = ["NamedRange", "Range", "Toggle", "TextChoice", "Choice", "FreeText"]
CREATOR_COLLECTIONS = ["OptionSet", "OptionList", "OptionCounter"]
RAW_BLOCKS = {"oot_settings", "mm_settings"}
HAND_WRITTEN_KEYS = {"games", "starting_game", "goal", "triforce_pieces_required", "triforce_pieces_total", "shared_items",
                     "unified_inventory", "form_logic_credit", "lost_woods_link", "mm_entrances", "cross_entrances",
                     "cross_entrance_percent", "oot_settings", "mm_settings", "oot_tricks", "mm_starting_items",
                     "start_inventory_from_pool"}

ap_root = None
Options = None
world_options = None
option_schema = None


def parse_arguments():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ap-root", type=pathlib.Path, required=True)
    arguments, rest = parser.parse_known_args()
    return arguments.ap_root.resolve(), rest


def load_archipelago(root):
    global Options, world_options, option_schema
    os.environ["SKIP_REQUIREMENTS_UPDATE"] = "1"
    sys.path.insert(0, str(root))
    os.chdir(root)
    import Options as archipelago_options  # noqa: E402  (Archipelago's, importable once its root is on the path)
    modules = load_world_package()
    Options = archipelago_options
    option_schema = modules["option_schema"]
    world_options = importlib.import_module("ship2ship.options")


def creator_widget(option):
    """What the options creator draws for an option class: the same checks as OptionsCreator.create_option."""
    for name in CREATOR_CHECKS:
        if issubclass(option, getattr(Options, name)):
            return name
    if any(issubclass(option, getattr(Options, name)) for name in CREATOR_COLLECTIONS):
        return "collection"
    return None


def our_options():
    """{attribute name: option class} of the world's own options, without Archipelago's common ones."""
    common = set(Options.PerGameCommonOptions.type_hints)
    return {name: cls for name, cls in world_options.Ship2ShipOptions.type_hints.items() if name not in common}


class CreatorTest(unittest.TestCase):
    def test_the_creator_still_makes_the_checks_this_test_mirrors(self):
        path = ap_root / CREATOR_FILE
        self.assertTrue(path.exists(), f"{path} is missing")
        source = path.read_text(encoding="utf-8")
        body = source[source.index("def create_option("):]
        body = body[:body.index("option_can_be_randomized")]
        self.assertEqual(re.findall(r"issubclass\(option, (\w+)\)", body.split("any(")[0]), CREATOR_CHECKS)
        self.assertIn("(OptionSet, OptionList, OptionCounter)", body)
        self.assertIn("This option isn't supported by the option creator", body)

    def test_every_option_the_creator_shows_is_drawn(self):
        shown = {name: cls for name, cls in our_options().items() if cls.visibility & Options.Visibility.simple_ui}
        self.assertTrue(shown)
        unsupported = {name: cls.__mro__[1].__name__ for name, cls in shown.items() if creator_widget(cls) is None}
        self.assertEqual(unsupported, {})

    def test_only_the_raw_blocks_are_hidden_from_the_creator(self):
        hidden = {name for name, cls in our_options().items() if not cls.visibility & Options.Visibility.simple_ui}
        self.assertEqual(hidden, RAW_BLOCKS)
        for name in hidden:
            self.assertTrue(our_options()[name].visibility & Options.Visibility.template, name)

    def test_every_set_names_its_valid_keys_so_the_creator_can_edit_it(self):
        for name, cls in our_options().items():
            if creator_widget(cls) == "collection":
                self.assertTrue(cls.valid_keys or cls.verify_item_name or cls.verify_location_name, name)
        for name in ("shared_items", "mm_entrances", "cross_entrances", "oot_tricks"):
            self.assertEqual(creator_widget(our_options()[name]), "collection", name)

    def test_the_tricks_are_the_games_name_tags(self):
        self.assertEqual(our_options()["oot_tricks"].valid_keys, option_schema.option_schema().trick_tags())


class TypedOptionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = option_schema.option_schema()
        cls.options = our_options()

    def test_the_world_has_its_own_options_and_one_per_setting(self):
        self.assertEqual(set(self.options), HAND_WRITTEN_KEYS | {o.key for o in self.schema.options})

    def test_each_option_is_the_creator_type_of_its_kind_with_the_games_default(self):
        kinds = {"toggle": Options.Toggle, "choice": Options.Choice, "range": Options.Range}
        for option in self.schema.options:
            cls = self.options[option.key]
            self.assertTrue(issubclass(cls, kinds[option.kind]), option.key)
            self.assertEqual(cls.default, option.default, option.key)
            self.assertEqual(cls.display_name, option.name, option.key)

    def test_a_choice_has_exactly_the_games_values(self):
        for option in (o for o in self.schema.options if o.kind == "choice"):
            cls = self.options[option.key]
            self.assertEqual(cls.name_lookup, {c.value: c.name for c in option.choices}, option.key)

    def test_a_range_covers_the_games_numbers(self):
        for option in (o for o in self.schema.options if o.kind == "range"):
            cls = self.options[option.key]
            self.assertEqual((cls.range_start, cls.range_end), (option.first, option.last), option.key)

    def test_a_default_yaml_asks_for_nothing_beyond_the_games_defaults(self):
        values = {key: cls.from_any(cls.default).value for key, cls in self.options.items()
                  if key in {o.key for o in self.schema.options}}
        for game in ("oot", "mm"):
            self.assertEqual(option_schema.settings_block(game, values, {}), {})

    def test_every_option_accepts_each_of_its_own_values_from_text(self):
        for option in self.schema.options:
            cls = self.options[option.key]
            if option.kind == "choice":
                for choice in option.choices:
                    self.assertEqual(cls.from_any(choice.name).value, choice.value, option.key)
            elif option.kind == "range":
                for number in (option.first, option.last):
                    self.assertEqual(cls.from_any(number).value, number, option.key)
            else:
                self.assertEqual((cls.from_any("on").value, cls.from_any("off").value), (1, 0), option.key)

    def test_a_yaml_of_0_3_0_with_only_the_raw_blocks_asks_for_what_it_always_did(self):
        raw_oot = {"gRandoSettings.ShuffleCows": 1, "gRandoSettings.MQDungeons": 2}
        raw_mm = {"gRando.Options.RO_ACCESS_DUNGEONS": 1}
        oot_block = self.options["oot_settings"].from_any(raw_oot).value
        mm_block = self.options["mm_settings"].from_any(raw_mm).value
        values = {o.key: o.default for o in self.schema.options}
        self.assertEqual(option_schema.settings_block("oot", values, oot_block), raw_oot)
        self.assertEqual(option_schema.settings_block("mm", values, mm_block), raw_mm)
        tricks = self.options["oot_tricks"].from_any(["VisCol", "NoSoA"])
        self.assertEqual(sorted(tricks.value), ["NoSoA", "VisCol"])

    def test_the_starting_items_are_a_counter_of_the_games_own_items_with_the_games_kit_as_default(self):
        cls = self.options["mm_starting_items"]
        self.assertTrue(issubclass(cls, Options.OptionCounter))
        self.assertEqual(dict(cls.default), dict(self.schema.starting_items.default))
        self.assertEqual(cls.valid_keys, frozenset(item.key for item in self.schema.starting_items.items))
        self.assertEqual(creator_widget(cls), "collection")
        self.assertEqual(cls.from_any(cls.default).value, cls.from_any(dict(cls.default)).value)

    def test_starting_items_the_menu_does_not_offer_or_too_many_of_one_are_refused(self):
        cls = self.options["mm_starting_items"]
        with self.assertRaises(Exception):
            cls.from_any({"RI_NOT_AN_ITEM": 1}).verify(None, "player", None)
        with self.assertRaises(Exception):
            cls.from_any({"RI_OCARINA": cls.max + 1}).verify(None, "player", None)
        self.assertEqual(sorted(cls.from_any({"RI_OCARINA": 1, "RI_HOOKSHOT": 0}).value.elements()), ["RI_OCARINA"])

    def test_an_unknown_trick_name_is_refused(self):
        with self.assertRaises(Exception):
            self.options["oot_tricks"].from_any(["NoSuchTrick"]).verify(None, "player", None)

    def test_every_typed_option_is_in_exactly_one_group_and_group_names_are_unique(self):
        groups = world_options.OPTION_GROUPS
        names = [group.name for group in groups]
        self.assertEqual(len(set(names)), len(names))
        placed = [cls for group in groups for cls in group.options]
        for option in self.schema.options:
            self.assertEqual(placed.count(self.options[option.key]), 1, option.key)


if __name__ == "__main__":
    ap_root, remaining = parse_arguments()
    load_archipelago(ap_root)
    unittest.main(argv=[sys.argv[0], *remaining], verbosity=2)
