"""Unit tests for the Ship2Ship apworld that need neither Archipelago nor comborando.

The world's own modules (tables, oracle, reach, seedout) never import Archipelago, so they are loaded here without
running apworld/ship2ship/__init__.py. The oracle is a fake: scripts/ap/fake_oracle.py over a four-check toy world.
Generation against the real Archipelago and comborando is the CI's job (scripts/ap/ap_generate.py).

  python -I scripts/ap/test_apworld.py
"""
import json
import pathlib
import re
import sys
import tempfile
import threading
import unittest
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
WORLD = ROOT / "apworld" / "ship2ship"
SCRIPTS = pathlib.Path(__file__).resolve().parent
FAKE_ORACLE = SCRIPTS / "fake_oracle.py"
HEADLESS = ROOT / "combo" / "ComboRandoHeadless.cpp"
SHARED_ITEMS_HEADER = ROOT / "combo" / "rando" / "SharedItems.h"
CROSS_ENTRANCE_HEADER = ROOT / "combo" / "rando" / "CrossEntrance.h"
LOST_WOODS_HEADER = ROOT / "combo" / "rando" / "ComboLostWoodsLink.h"


sys.path.insert(0, str(SCRIPTS))
from world_modules import load_module, load_world_package  # noqa: E402

load_world_package()
from ship2ship import layout, option_schema, oracle, reach, relevance, seedout, tables  # noqa: E402

pack_apworld = load_module("pack_apworld", SCRIPTS / "pack_apworld.py")
update_tables = load_module("update_tables", SCRIPTS / "update_tables.py")
update_options_schema = load_module("update_options_schema", SCRIPTS / "update_options_schema.py")
make_yaml_template = load_module("make_yaml_template", SCRIPTS / "make_yaml_template.py")

KNOWN = {"Key (OoT)": 1, "Mask (MM)": 2, "Blue Rupee (OoT)": 3, "Triforce Piece (OoT)": 4,
         "Piece of the Triforce (MM)": 5}


def fake_command(*extra):
    return [sys.executable, "-I", str(FAKE_ORACLE), "--oracle", *extra]


def started_fake(*extra):
    process = oracle.OracleProcess(fake_command(*extra), str(SCRIPTS))
    process.check_protocol()
    return process


def default_settings(**changes):
    values = dict(triforce_hunt=False, pieces_required=10, pieces_total=14, shared_items=frozenset(),
                  unified_inventory=False, form_logic_credit=False, lost_woods_link=True, mm_entrances=frozenset(),
                  cross_entrances=frozenset(), cross_entrance_percent=50)
    values.update(changes)
    return oracle.OpenSettings(**values)


class TablesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tables = tables.static_tables()

    def test_every_name_has_a_game_tag_and_an_id_in_its_games_range(self):
        for table, ids in (("items", self.tables.item_ids), ("locations", self.tables.location_ids)):
            for name, number in ids.items():
                game, _ = tables.split_ap_name(name)
                base = {"oot": 1_000_000, "mm": 2_000_000}[game]
                self.assertTrue(base < number < base + 1_000_000, f"{table}: {name} = {number}")
            self.assertEqual(len(set(ids.values())), len(ids), f"{table} reuses an id")

    def test_split_and_join_names(self):
        self.assertEqual(tables.split_ap_name("Progressive Hookshot (OoT)"), ("oot", "Progressive Hookshot"))
        self.assertEqual(tables.ap_name("mm", "Hookshot"), "Hookshot (MM)")
        with self.assertRaises(ValueError):
            tables.split_ap_name("Victory")

    def test_the_names_the_code_relies_on_exist(self):
        for name in tables.TRIFORCE_PIECE_NAMES:
            self.assertEqual(self.tables.item_facts[name].item_class, tables.CLASS_PROGRESSION, name)
        for name in tables.STATIC_FILLER_NAMES:
            self.assertEqual(self.tables.item_facts[name].item_class, tables.CLASS_FILLER, name)

    def test_item_class_follows_the_oracle_rule(self):
        self.assertEqual(tables.item_class_of("junk", False, True), tables.CLASS_TRAP)
        self.assertEqual(tables.item_class_of("major", True, False), tables.CLASS_PROGRESSION)
        self.assertEqual(tables.item_class_of("junk", False, False), tables.CLASS_FILLER)
        self.assertEqual(tables.item_class_of("mask", False, False), tables.CLASS_USEFUL)
        self.assertEqual(tables.strongest_class(tables.CLASS_FILLER, tables.CLASS_PROGRESSION), tables.CLASS_PROGRESSION)

    def test_groups_cover_every_name_and_never_collide_with_one(self):
        item_groups, location_groups = self.tables.item_groups(), self.tables.location_groups()
        self.assertEqual(set().union(*(item_groups[g] for g in ("OoT", "MM"))), set(self.tables.item_ids))
        self.assertEqual(set().union(*(location_groups[g] for g in ("OoT", "MM"))), set(self.tables.location_ids))
        self.assertFalse(set(item_groups) & set(self.tables.item_ids))
        self.assertFalse(set(location_groups) & set(self.tables.location_ids))
        self.assertIn("Small Keys", item_groups)
        self.assertEqual(tables.area_group_name("mm", "in Termina Field"), "MM: Termina Field")

    def test_shared_families_match_the_header_and_name_real_items(self):
        header = SHARED_ITEMS_HEADER.read_text(encoding="utf-8")
        start = header.index("inline const SharedFamilyDef* SharedFamilyTable()")
        rows = re.findall(r'\{\s*SF_\w+,\s*"(\w+)",.*?,\s*"([^"]*)",\s*"([^"]*)",\s*\d+,',
                          header[start:header.index("return table;", start)], re.S)
        self.assertEqual({key: (oot, mm or None) for key, oot, mm in rows},
                         {key: (f.oot_name, f.mm_name) for key, f in self.tables.shared_families.items()})
        for family in self.tables.shared_families.values():
            for name in family.ap_names():
                self.assertIn(name, self.tables.item_ids)

    def test_entrance_keys_match_the_header(self):
        header = CROSS_ENTRANCE_HEADER.read_text(encoding="utf-8")

        def keys_of(function_marker, struct_marker):
            body = header[header.index(struct_marker):]
            body = body[body.index(function_marker):]
            return re.findall(r'j\.value\("(\w+)"', body[:body.index("\n    }\n")])

        self.assertEqual(keys_of("static EntranceSettings FromJson", "struct EntranceSettings"),
                         list(tables.MM_ENTRANCE_KEYS))
        self.assertEqual([k for k in keys_of("static CrossSettings FromJson", "struct CrossSettings")
                          if k != "percent"], list(tables.CROSS_ENTRANCE_KEYS))

    def test_a_table_that_disagrees_with_its_groups_is_refused(self):
        files = {name: (WORLD / "data" / name).read_bytes() for name in ("ids.json", "groups.json",
                                                                          "shared_families.json")}
        ids = json.loads(files["ids.json"])
        ids["items"]["Extra Item (OoT)"] = 1_999_999
        files["ids.json"] = json.dumps(ids).encode()
        with self.assertRaises(ValueError):
            tables.load_tables(lambda name: files[name])


class UpdateTablesTest(unittest.TestCase):
    def test_groups_are_built_from_a_dump(self):
        dump = {"items": [{"apName": "A (OoT)", "category": "major", "advancement": True, "trap": False}],
                "locations": [{"apName": "L (MM)", "area": "in Somewhere"}]}
        self.assertEqual(update_tables.build_groups(dump),
                         {"version": 1, "items": {"A (OoT)": {"category": "major", "advancement": True, "trap": False}},
                          "locations": {"L (MM)": "in Somewhere"}})


class ReachCacheTest(unittest.TestCase):
    def make_cache(self, delay_event=None):
        self.asked = []

        def ask(request):
            self.asked.append(request)
            if delay_event:
                delay_event.wait(5)
            return {"mask": "5", "win": {"ganon": True, "majora": False, "pieces": 0, "won": False}}

        return reach.ReachCache(ask, KNOWN)

    def test_the_key_is_sorted_and_drops_unknown_items_zeroes_and_triforce_pieces(self):
        key = reach.reach_key({"Mask (MM)": 1, "Key (OoT)": 2, "Victory": 1, "Blue Rupee (OoT)": 0,
                               "Triforce Piece (OoT)": 3}, KNOWN)
        self.assertEqual(key, (("Key (OoT)", 2), ("Mask (MM)", 1)))

    def test_the_request_names_items_by_the_games_own_names_per_game(self):
        request = reach.request_for((("Key (OoT)", 2), ("Mask (MM)", 1)))
        self.assertEqual(request, {"cmd": "reach", "items": {"oot": {"Key": 2}, "mm": {"Mask": 1}}})

    def test_counting_pieces_covers_both_games(self):
        self.assertEqual(reach.count_pieces({"Triforce Piece (OoT)": 3, "Piece of the Triforce (MM)": 2, "Key (OoT)": 9}), 5)

    def test_the_same_items_ask_once_whatever_their_order_or_pieces(self):
        cache = self.make_cache()
        first = cache.answer({"Key (OoT)": 1, "Mask (MM)": 1})
        again = cache.answer({"Mask (MM)": 1, "Key (OoT)": 1, "Triforce Piece (OoT)": 4})
        self.assertIs(first, again)
        self.assertEqual(len(self.asked), 1)
        self.assertEqual(first.mask, 5)
        self.assertTrue(first.ganon)
        cache.answer({"Key (OoT)": 2})
        self.assertEqual((len(self.asked), cache.misses, len(cache)), (2, 2, 2))

    def test_threads_asking_for_the_same_items_share_one_question(self):
        release = threading.Event()
        cache = self.make_cache(release)
        results = []
        threads = [threading.Thread(target=lambda: results.append(cache.answer({"Key (OoT)": 1}))) for _ in range(12)]
        for thread in threads:
            thread.start()
        release.set()
        for thread in threads:
            thread.join(10)
        self.assertEqual(len(results), 12)
        self.assertEqual(len(self.asked), 1)

    def test_the_win_rules(self):
        both = oracle.ReachAnswer(1, True, True)
        ganon_only = oracle.ReachAnswer(1, True, False)
        self.assertTrue(oracle.is_won(oracle.WIN_BOSSES, both, 0, 0))
        self.assertFalse(oracle.is_won(oracle.WIN_BOSSES, ganon_only, 0, 0))
        self.assertTrue(oracle.is_won(oracle.WIN_GANON, ganon_only, 0, 0))
        self.assertFalse(oracle.is_won(oracle.WIN_MAJORA, ganon_only, 0, 0))
        self.assertFalse(oracle.is_won(oracle.WIN_PIECES, both, 9, 10))
        self.assertTrue(oracle.is_won(oracle.WIN_PIECES, ganon_only, 10, 10))


class RelevanceTest(unittest.TestCase):
    @staticmethod
    def toy_answer(items):
        """Bit 1 needs an Arrow, bit 2 needs two Rupees and the Key; Junk matters to nothing."""
        arrows, rupees, key = items.get("Arrow", 0), items.get("Rupee", 0), items.get("Key", 0)
        return (True, arrows >= 1, rupees >= 2 and key >= 1)

    def test_only_the_junk_the_logic_reads_is_reported(self):
        pool = {"Key": 1, "Arrow": 3, "Rupee": 2, "Junk": 5}
        self.assertEqual(relevance.logic_relevant_names(pool, ["Junk", "Rupee", "Arrow"], self.toy_answer),
                         ["Arrow", "Rupee"])

    def test_the_progression_item_is_never_a_candidate_unless_asked(self):
        pool = {"Key": 1, "Arrow": 3, "Rupee": 2}
        self.assertEqual(relevance.logic_relevant_names(pool, ["Arrow"], self.toy_answer), ["Arrow"])

    def test_nothing_is_reported_when_junk_is_only_junk(self):
        self.assertEqual(relevance.logic_relevant_names({"Key": 1, "Junk": 4}, ["Junk"], self.toy_answer), [])

    def test_a_name_needed_only_together_with_another_is_found(self):
        def both(items):
            return items.get("A", 0) >= 1 and items.get("B", 0) >= 1

        self.assertEqual(relevance.logic_relevant_names({"A": 1, "B": 1, "C": 1}, ["C", "B", "A"], both), ["A", "B"])


class LayoutTest(unittest.TestCase):
    @staticmethod
    def opened(never=(), win=oracle.WIN_BOSSES, required=0):
        pool = (oracle.PoolEntry("oot", "Key", 2, "progression", "major", True),)
        return oracle.OpenedWorld(locations=(("oot", "L0"),), never_reachable=frozenset(never), pool=pool,
                                  win_condition=win, required_pieces=required, effective={})

    @staticmethod
    def answers(first_sphere_mask, everything):
        return lambda owned: everything if owned else oracle.ReachAnswer(first_sphere_mask, False, False)

    def test_a_layout_that_can_be_won_and_started_is_acceptable(self):
        report = layout.assess_layout(self.opened(), {"Key (OoT)": 2},
                                      self.answers(0b11, oracle.ReachAnswer(0b111, True, True)))
        self.assertEqual((report.winnable, report.first_sphere, report.never_reachable), (True, 2, 0))
        self.assertTrue(report.acceptable)

    def test_an_empty_first_sphere_or_unreachable_checks_or_no_win_is_not_acceptable(self):
        everything = oracle.ReachAnswer(0b111, True, True)
        empty_start = layout.assess_layout(self.opened(), {"Key (OoT)": 2}, self.answers(0, everything))
        cut_off = layout.assess_layout(self.opened(never=[3, 4]), {"Key (OoT)": 2}, self.answers(1, everything))
        no_win = layout.assess_layout(self.opened(), {"Key (OoT)": 2},
                                      self.answers(1, oracle.ReachAnswer(0b111, True, False)))
        self.assertFalse(empty_start.acceptable)
        self.assertFalse(cut_off.acceptable)
        self.assertFalse(no_win.acceptable)
        self.assertLess(cut_off.rank, no_win.rank)
        self.assertLess(cut_off.rank, empty_start.rank)

    def test_a_hunt_is_won_by_the_pieces_in_the_pool(self):
        opened = self.opened(win=oracle.WIN_PIECES, required=2)
        everything = oracle.ReachAnswer(1, False, False)
        enough = layout.assess_layout(opened, {"Triforce Piece (OoT)": 2}, self.answers(1, everything))
        short = layout.assess_layout(opened, {"Triforce Piece (OoT)": 1}, self.answers(1, everything))
        self.assertTrue(enough.winnable)
        self.assertFalse(short.winnable)

    def test_pool_counts_use_ap_names_and_add_up_entries(self):
        opened = oracle.OpenedWorld(
            locations=(), never_reachable=frozenset(), effective={}, win_condition=oracle.WIN_BOSSES, required_pieces=0,
            pool=(oracle.PoolEntry("oot", "Key", 1, "progression", "major", True),
                  oracle.PoolEntry("oot", "Key", 2, "filler", "junk", False),
                  oracle.PoolEntry("mm", "Key", 1, "progression", "major", True)))
        self.assertEqual(layout.pool_counts(opened), {"Key (OoT)": 3, "Key (MM)": 1})


class OracleProcessTest(unittest.TestCase):
    def test_hello_open_reach_and_finalize_through_a_real_pipe(self):
        process = started_fake()
        self.addCleanup(process.close)
        self.assertEqual(process.library, {"ship2ship": "fake"})
        opened = oracle.parse_opened(process.call(default_settings().to_request(7, "label")))
        self.assertEqual(opened.locations[3], ("mm", "M0"))
        self.assertEqual(opened.win_condition, oracle.WIN_BOSSES)
        self.assertEqual([e.item_class for e in opened.pool], ["progression", "progression", "filler"])
        answer = oracle.parse_reach(process.call(reach.request_for((("Key (OoT)", 2), ("Mask (MM)", 1)))))
        self.assertEqual(answer.mask, 0b1111)
        self.assertTrue(answer.ganon and answer.majora)
        seed = process.call(seedout.finalize_request([seedout.own_placement("oot", "L0", "oot", "Key")]))["seed"]
        self.assertEqual(seed["placements"][0]["item"], {"game": "oot", "name": "Key"})

    def test_many_threads_never_get_each_others_answers(self):
        process = started_fake()
        self.addCleanup(process.close)
        failures = []

        def worker(keys):
            for _ in range(60):
                answer = oracle.parse_reach(process.call(reach.request_for((("Key (OoT)", keys),))))
                if answer.mask != [0b0001, 0b0011, 0b0111][keys]:
                    failures.append((keys, answer.mask))

        threads = [threading.Thread(target=worker, args=(n % 3,)) for n in range(9)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join(30)
        self.assertEqual(failures, [])

    def test_a_refusal_carries_the_oracles_reason(self):
        process = started_fake()
        self.addCleanup(process.close)
        with self.assertRaisesRegex(oracle.OracleError, "asked to fail"):
            process.call({"cmd": "fail"})

    def test_an_oracle_that_dies_says_what_it_printed(self):
        process = started_fake("--die-on-reach")
        self.addCleanup(process.close)
        with self.assertRaisesRegex(oracle.OracleError, "exited during 'reach'.*dying on reach"):
            process.call(reach.request_for(()))

    def test_another_protocol_version_is_refused(self):
        process = oracle.OracleProcess(fake_command("--protocol", "2"), str(SCRIPTS))
        self.addCleanup(process.close)
        with self.assertRaisesRegex(oracle.OracleError, "protocol 1.*speaks 2"):
            process.check_protocol()

    def test_a_missing_executable_is_an_oracle_error(self):
        with self.assertRaisesRegex(oracle.OracleError, "could not start"):
            oracle.OracleProcess.start(str(SCRIPTS / "no-such-comborando"), str(SCRIPTS))


class OpenSettingsTest(unittest.TestCase):
    def test_the_request_has_the_shape_comborandos_open_reads(self):
        request = default_settings(triforce_hunt=True, shared_items=frozenset({"hookshot", "bows"}),
                                   mm_entrances=frozenset({"dungeon"}), cross_entrances=frozenset({"overworld"}),
                                   oot_settings={"gRandoSettings.ShuffleCows": True},
                                   oot_tricks=frozenset({"b", "a"})).to_request(5, "seed")
        self.assertEqual(request["goal"], {"type": "triforceHunt", "requiredPieces": 10, "totalPieces": 14})
        self.assertEqual(request["sharedItems"], ["bows", "hookshot"])
        self.assertEqual(request["startingGame"], "OOT")
        self.assertEqual(request["entranceSettings"]["mm"]["dungeon"], True)
        self.assertEqual(request["entranceSettings"]["mm"]["mixed"], False)
        self.assertEqual(request["entranceSettings"]["cross"], {"overworld": True, "interior": False,
                                                                 "dungeon": False, "percent": 50})
        self.assertEqual(request["settings"]["oot"], {"settings": {"gRandoSettings.ShuffleCows": 1},
                                                      "enabledTricks": ["a", "b"]})
        json.dumps(request)

    def test_the_starting_game_goes_into_the_request_and_defaults_to_ocarina_of_time(self):
        self.assertEqual(default_settings().to_request(5, "seed")["startingGame"], "OOT")
        self.assertEqual(default_settings(starting_game=oracle.START_MM).to_request(5, "seed")["startingGame"], "MM")
        with self.assertRaisesRegex(ValueError, "starting game"):
            default_settings(starting_game="random").to_request(5, "seed")

    def test_every_key_it_sends_is_one_the_open_handler_reads(self):
        source = HEADLESS.read_text(encoding="utf-8")
        handler = source[source.index("auto openWorld"):source.index("auto finalizeWorld")]
        for header in (LOST_WOODS_HEADER, CROSS_ENTRANCE_HEADER):  # keys the handler reads through these
            handler += header.read_text(encoding="utf-8")
        request = default_settings().to_request(5, "seed")
        for key in (*(k for k in request if k != "cmd"), "mm", "cross", "oot", "enabledTricks", "percent"):
            self.assertTrue(f'"{key}"' in handler, f"openWorld does not read '{key}'")

    def test_settings_that_are_not_numbers_or_text_are_refused(self):
        with self.assertRaisesRegex(ValueError, "whole number or text"):
            default_settings(mm_settings={"gRando.X": 1.5}).to_request(1, "s")
        with self.assertRaisesRegex(ValueError, "not a setting name"):
            default_settings(oot_settings={3: 1}).to_request(1, "s")


class StartingGameTest(unittest.TestCase):
    def test_each_choice_maps_to_its_game(self):
        self.assertEqual(oracle.starting_game_of("ocarina_of_time"), "OOT")
        self.assertEqual(oracle.starting_game_of("majoras_mask"), "MM")

    def test_the_option_names_match_the_resolver_and_leave_random_to_archipelago(self):
        source = (WORLD / "options.py").read_text(encoding="utf-8")
        for key in ("option_ocarina_of_time = 0", "option_majoras_mask = 1"):
            self.assertIn(key, source)
        # Archipelago's Choice adds "random" itself and refuses a class that defines it.
        self.assertNotIn("option_random", source)
        self.assertEqual(oracle.CHOICE_MM, "majoras_mask")

    def test_an_oracle_that_opens_the_world_in_the_other_game_is_noticed(self):
        process = started_fake()
        try:
            for game, other in (("OOT", "MM"), ("MM", "OOT")):
                opened = oracle.parse_opened(process.call(default_settings(starting_game=game).to_request(5, "seed")))
                self.assertEqual(oracle.starting_game_mismatch(opened, game), "")
                self.assertIn(f"start in {other}", oracle.starting_game_mismatch(opened, other))
        finally:
            process.close()


class SeedOutputTest(unittest.TestCase):
    def test_a_seed_survives_the_slot_data_round_trip_and_shrinks(self):
        seed = {"games": "ootmm", "oot": {"placements": {f"Check {i}": f"Item {i % 40}" for i in range(6000)}}}
        text = seedout.encode_seed(seed)
        self.assertEqual(seedout.decode_seed(text), seed)
        self.assertLess(len(text), len(json.dumps(seed)) // 2)

    def test_slot_data_is_plain_json_with_the_encoding_named(self):
        data = seedout.slot_data_for({"a": 1}, {"startingGame": "OOT"}, {"ship2ship": "0.3.0"}, 99, 1)
        self.assertEqual(json.loads(json.dumps(data)), data)
        self.assertEqual((data["seed_encoding"], data["master_seed"], data["oracle_protocol"]), ("zlib+base64", 99, 1))
        self.assertEqual(seedout.decode_seed(data["seed"]), {"a": 1})

    def test_placement_shapes(self):
        self.assertEqual(seedout.other_placement("mm", "Check", "Slot 2", "Sword", True, "progression"),
                         {"game": "mm", "check": "Check",
                          "other": {"player": "Slot 2", "name": "Sword", "advancement": True,
                                    "class": "progression"}})
        self.assertEqual(seedout.other_players_items({"archipelago": {"otherPlayersItems": [1]}}), [1])
        self.assertEqual(seedout.other_players_items({}), [])

    def test_the_class_follows_the_classification_flags_progression_first(self):
        # (advancement, useful, trap) -> class; Archipelago sets progression and useful together on some items
        expected = {(True, True, False): "progression", (True, False, False): "progression",
                    (False, True, False): "useful", (False, True, True): "useful", (False, False, True): "trap",
                    (False, False, False): "filler"}
        for flags, name in expected.items():
            self.assertEqual(tables.foreign_item_class(*flags), name, flags)

    def test_the_finalize_request_names_the_slot_and_the_room_only_when_asked(self):
        placements = [seedout.own_placement("oot", "L0", "oot", "Key")]
        self.assertNotIn("archipelago", seedout.finalize_request(placements))
        self.assertEqual(seedout.finalize_request(placements, "Link", "AP_42")["archipelago"],
                         {"slotName": "Link", "seedName": "AP_42"})


class UpdateOptionsSchemaTest(unittest.TestCase):
    def test_a_setting_with_the_values_off_and_on_is_a_toggle(self):
        shape = update_options_schema.classify({"values": ["Off", "On"], "default": 1})
        self.assertEqual(shape, {"kind": "toggle", "default": 1})
        self.assertEqual(update_options_schema.classify({"values": ["No", "Yes"], "default": 0})["kind"], "choice")

    def test_numbers_in_equal_steps_are_a_range_that_remembers_its_step(self):
        shape = update_options_schema.classify({"values": ["0", "5", "10", "15"], "default": 2})
        self.assertEqual(shape, {"kind": "range", "default": 10,
                                 "range": {"first": 0, "last": 15, "step": 5, "cvarFirst": 0}})
        words = update_options_schema.classify({"values": ["1 Heart", "2 Heart", "3 Heart"], "default": 0})
        self.assertEqual(words["kind"], "range")

    def test_anything_else_with_numbers_stays_a_choice(self):
        for values in (["Off", "1", "2", "3"], ["1", "2"], ["1", "2", "4"], ["A 1", "B 2", "A 3"]):
            self.assertEqual(update_options_schema.classify({"values": values, "default": 0})["kind"], "choice",
                             values)

    def test_a_choice_names_every_value_for_a_yaml_and_never_twice(self):
        values = ["Deku Only", "Off!", "Off?", "Random", "50%", "Don't Skip"]
        shape = update_options_schema.classify({"values": values, "default": 1})
        self.assertEqual([c["name"] for c in shape["choices"]],
                         ["deku_only", "off", "off_2", "random_value", "value_50", "dont_skip"])
        self.assertEqual([c["value"] for c in shape["choices"]], [0, 1, 2, 3, 4, 5])

    def test_majoras_mask_options_keep_their_stored_numbers(self):
        shape = update_options_schema.classify_mm({"kind": "range", "min": 1, "max": 20, "default": 3})
        self.assertEqual(shape["range"], {"first": 1, "last": 20, "step": 1, "cvarFirst": 1})
        choice = update_options_schema.classify_mm({"kind": "choice", "default": 3,
                                                    "values": [{"value": 0, "name": "Anywhere"},
                                                               {"value": 3, "name": "Vanilla"}]})
        self.assertEqual([(c["name"], c["value"]) for c in choice["choices"]], [("anywhere", 0), ("vanilla", 3)])

    def test_keys_come_from_the_setting_names(self):
        self.assertEqual(update_options_schema.key_of("oot", "gRandoSettings.GbkStoneCount"), "oot_gbk_stone_count")
        self.assertEqual(update_options_schema.key_of("mm", "gRando.Options.RO_SHUFFLE_SONG_WARP_SONGS"),
                         "mm_shuffle_song_warp_songs")

    def test_the_language_file_names_a_setting(self):
        lang = {"randomizer": {"settings": {"shuffle_cows": {"name": "Shuffle Cows", "description": ["A ", "b"]}}}}
        self.assertEqual(update_options_schema.lang_entry(lang, "randomizer.settings.shuffle_cows.name"),
                         ("Shuffle Cows", "A b"))

    def test_a_menu_group_names_the_section_of_its_settings_and_subgroups(self):
        groups = [{"name": "Shuffle Items", "options": ["a"], "subGroups": []},
                  {"name": "Starting Inventory", "options": [], "subGroups": ["Items"]},
                  {"name": "Items", "options": ["b"], "subGroups": []}]
        lookup = update_options_schema.oot_group_lookup(groups)
        self.assertEqual((lookup["a"], lookup["b"]), ("Shuffle Items", "Starting Inventory: Items"))


class OptionSchemaTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = option_schema.option_schema()

    def defaults(self):
        return {o.key: o.default for o in self.schema.options}

    def test_every_game_has_options_and_the_oot_tricks_are_listed(self):
        self.assertTrue(self.schema.of_game("oot") and self.schema.of_game("mm"))
        self.assertIn("VisCol", self.schema.trick_tags())
        self.assertEqual(len(self.schema.trick_tags()), len(self.schema.tricks))

    def test_keys_and_settings_are_unique_and_keep_the_games_prefix(self):
        keys = [o.key for o in self.schema.options]
        cvars = [o.cvar for o in self.schema.options]
        self.assertEqual(len(set(keys)), len(keys))
        self.assertEqual(len(set(cvars)), len(cvars))
        for option in self.schema.options:
            self.assertRegex(option.key, r"^(oot|mm)_[a-z0-9_]+$")
            self.assertTrue(option.key.startswith(option.game + "_"), option.key)
            self.assertTrue(option.name and option.group.startswith({"oot": "OoT: ", "mm": "MM: "}[option.game]))

    def test_no_key_collides_with_an_option_the_world_has_already(self):
        taken = {"games", "goal", "triforce_pieces_required", "triforce_pieces_total", "shared_items",
                 "unified_inventory", "form_logic_credit", "lost_woods_link", "mm_entrances", "cross_entrances",
                 "cross_entrance_percent", "oot_settings", "mm_settings", "oot_tricks", "start_inventory_from_pool"}
        self.assertFalse(taken & {o.key for o in self.schema.options})

    def test_every_default_is_one_of_the_options_own_values(self):
        for option in self.schema.options:
            if option.kind == "toggle":
                self.assertIn(option.default, (0, 1), option.key)
            elif option.kind == "choice":
                self.assertIn(option.default, [c.value for c in option.choices], option.key)
            else:
                self.assertTrue(option.first <= option.default <= option.last, option.key)
                self.assertEqual((option.default - option.first) % option.step, 0, option.key)

    def test_choices_are_named_for_a_yaml_and_stored_numbers_do_not_repeat(self):
        for option in self.schema.options:
            names = [c.name for c in option.choices]
            self.assertEqual(len(set(names)), len(names), option.key)
            self.assertEqual(len({c.value for c in option.choices}), len(names), option.key)
            for name in names:
                self.assertRegex(name, r"^[a-z0-9_]+$", option.key)
                self.assertNotEqual(name, "random", option.key)

    def test_a_range_maps_back_to_the_number_the_game_stores(self):
        for option in (o for o in self.schema.options if o.kind == "range"):
            stored = [option.to_cvar(v) for v in range(option.first, option.last + 1, option.step)]
            self.assertEqual(stored, list(range(option.cvar_first, option.cvar_first + len(stored))), option.key)

    def test_a_step_rounds_a_number_down_to_the_step_below(self):
        stepped = next(o for o in self.schema.options if o.kind == "range" and o.step > 1)
        self.assertEqual(stepped.to_cvar(stepped.first + stepped.step + 1),
                         stepped.to_cvar(stepped.first + stepped.step))

    def test_untouched_options_ask_for_exactly_what_empty_blocks_ask_for(self):
        for game in ("oot", "mm"):
            self.assertEqual(option_schema.typed_settings(game, self.defaults()), {})
        request = default_settings(oot_settings=option_schema.settings_block("oot", self.defaults(), {}),
                                   mm_settings=option_schema.settings_block("mm", self.defaults(), {}))
        self.assertEqual(request.to_request(7, "s"), default_settings().to_request(7, "s"))

    def test_a_changed_option_writes_its_setting_and_the_raw_block_wins(self):
        toggle = next(o for o in self.schema.options if o.kind == "toggle" and o.game == "oot")
        values = {**self.defaults(), toggle.key: 1 - toggle.default}
        self.assertEqual(option_schema.settings_block("oot", values, {}), {toggle.cvar: 1 - toggle.default})
        self.assertEqual(option_schema.settings_block("oot", values, {toggle.cvar: toggle.default}),
                         {toggle.cvar: toggle.default})
        self.assertEqual(option_schema.settings_block("mm", values, {}), {})
        self.assertIn("gRandoSettings.X", option_schema.settings_block("oot", values, {"gRandoSettings.X": 3}))

    def test_starting_items_become_the_games_list_in_the_menus_order(self):
        schema = self.schema
        kit = option_schema.starting_items_list(schema.starting_items.default, schema)
        # The game's own kit, in the order the game lists it: a default YAML must ask for exactly that list.
        self.assertEqual(kit, ["RI_PROGRESSIVE_SWORD", "RI_SHIELD_HERO", "RI_OCARINA", "RI_SONG_TIME"])
        self.assertEqual(kit, list(schema.starting_items.default_list))
        self.assertEqual(option_schema.starting_items_list({}, schema), [])
        self.assertEqual(option_schema.starting_items_list({"RI_PROGRESSIVE_SWORD": 2, "RI_OCARINA": 1}, schema),
                         ["RI_PROGRESSIVE_SWORD", "RI_OCARINA", "RI_PROGRESSIVE_SWORD"])
        with self.assertRaises(ValueError):
            option_schema.starting_items_list({"RI_OCARINA": 2}, schema)
        with self.assertRaises(ValueError):
            option_schema.starting_items_list({"RI_NOT_AN_ITEM": 1}, schema)

    def test_the_starting_items_are_sent_only_for_majoras_mask_and_only_when_the_values_hold_them(self):
        values = {**self.defaults(), option_schema.MM_STARTING_ITEMS_KEY: {"RI_OCARINA": 1}}
        self.assertEqual(option_schema.typed_settings("mm", values), {oracle.STARTING_ITEMS_SETTING: ["RI_OCARINA"]})
        self.assertEqual(option_schema.typed_settings("oot", values), {})
        self.assertEqual(option_schema.typed_settings("mm", self.defaults()), {})

    def test_the_starting_items_list_is_the_one_list_the_oracle_takes(self):
        cleaned = oracle.clean_game_settings("MM", {oracle.STARTING_ITEMS_SETTING: ["RI_OCARINA"], "gRando.X": True})
        self.assertEqual(cleaned, {oracle.STARTING_ITEMS_SETTING: ["RI_OCARINA"], "gRando.X": 1})
        with self.assertRaises(ValueError):
            oracle.clean_game_settings("MM", {"gRando.ExcludedChecks": ["a"]})
        with self.assertRaises(ValueError):
            oracle.clean_game_settings("MM", {oracle.STARTING_ITEMS_SETTING: [1]})
        with self.assertRaises(ValueError):
            oracle.clean_game_settings("MM", {oracle.STARTING_ITEMS_SETTING: "RI_OCARINA"})

    def test_a_schema_of_another_version_is_refused(self):
        with self.assertRaises(ValueError):
            option_schema.parse_schema({"version": 0})


class PackagingTest(unittest.TestCase):
    def test_the_apworld_has_one_folder_and_a_loadable_manifest(self):
        with tempfile.TemporaryDirectory() as folder:
            out = pack_apworld.pack(WORLD, pathlib.Path(folder) / "ship2ship.apworld")
            with zipfile.ZipFile(out) as archive:
                names = set(archive.namelist())
                manifest = json.loads(archive.read("ship2ship/archipelago.json"))
            self.assertTrue(all(name.startswith("ship2ship/") for name in names))
            for required in ("__init__.py", "data/ids.json", "data/groups.json", "data/shared_families.json", "data/options_schema.json",
                             "docs/setup_en.md", "docs/en_Ship2Ship.md", "docs/tricks_en.md"):
                self.assertIn(f"ship2ship/{required}", names)
            self.assertFalse([n for n in names if "__pycache__" in n])
            self.assertEqual((manifest["game"], manifest["compatible_version"], manifest["version"]),
                             ("Ship2Ship", 7, 7))
            self.assertRegex(manifest["minimum_ap_version"], r"^\d+\.\d+\.\d+$")


class YamlTemplateTest(unittest.TestCase):
    def test_a_template_of_the_world_passes(self):
        template = "\ufeffname: Player\ngame: Ship2Ship\n".encode("utf-8")
        self.assertEqual(make_yaml_template.checked(template), template)

    def test_an_empty_template_or_another_games_fails(self):
        for template in (b"", b" \n", b"game: Other\n"):
            with self.assertRaises(SystemExit, msg=template):
                make_yaml_template.checked(template)


if __name__ == "__main__":
    unittest.main(verbosity=2)
