"""The typed options' data: every randomizer setting of both games, as scripts/ap/update_options_schema.py wrote it into
data/options_schema.json from the games' own option definitions.

Nothing here imports Archipelago. schema_options.py builds the option classes from these entries, and the oracle's
`settings` block is made from the chosen values by `typed_settings`. A choice's or toggle's value in Archipelago is the
game's own stored number, so it maps to itself; a range may start above the game's first value or skip numbers (a price
in steps of 5), and `to_cvar` maps it back.
"""
import functools
import json
import pkgutil
from dataclasses import dataclass
from typing import Any, Dict, FrozenSet, List, Mapping, Tuple

from .oracle import STARTING_ITEMS_SETTING
from .tables import MM, OOT

SCHEMA_VERSION = 1
SCHEMA_FILE = "data/options_schema.json"

KIND_TOGGLE = "toggle"
KIND_CHOICE = "choice"
KIND_RANGE = "range"

MM_STARTING_ITEMS_KEY = "mm_starting_items"  # the option's attribute name; its value is {item name: count}


@dataclass(frozen=True)
class Choice:
    name: str  # the option name in a YAML: "deku_only"
    label: str  # the game's own text: "Deku Only"
    value: int  # the number the game stores


@dataclass(frozen=True)
class SchemaOption:
    key: str  # the attribute name in the apworld's options: "oot_shuffle_cows"
    game: str
    cvar: str
    name: str  # display name
    description: str
    group: str
    kind: str
    default: int  # in this option's own values: 0 or 1, a choice's value, or a range's number
    choices: Tuple[Choice, ...] = ()
    first: int = 0  # range: the lowest number, the step between numbers and the number the game stores for the lowest
    last: int = 0
    step: int = 1
    cvar_first: int = 0

    def to_cvar(self, value: int) -> int:
        """The number to store in the game's setting for an Archipelago value of this option."""
        if self.kind != KIND_RANGE:
            return int(value)
        return self.cvar_first + (int(value) - self.first) // self.step


@dataclass(frozen=True)
class Trick:
    tag: str  # the stable name tag the seed files and the oracle use: "VisCol"
    name: str
    area: str
    quest: str
    difficulty: Tuple[str, ...]
    description: str


@dataclass(frozen=True)
class StartingItem:
    key: str  # the item's spoiler name, which is what the game's config stores: "RI_OCARINA"
    label: str  # the game's name for it
    category: str
    most: int  # how many of it the game's menu lets a player add


@dataclass(frozen=True)
class StartingItems:
    default_list: Tuple[str, ...]  # Majora's Mask's own kit, in the order the game lists it
    items: Tuple[StartingItem, ...]  # every item the list may hold, in the menu's order

    @property
    def default(self) -> Dict[str, int]:
        """The kit as {item: count}."""
        counts: Dict[str, int] = {}
        for name in self.default_list:
            counts[name] = counts.get(name, 0) + 1
        return counts

    def item(self, key: str) -> StartingItem:
        for item in self.items:
            if item.key == key:
                return item
        raise KeyError(key)

    def most_of_any(self) -> int:
        return max(item.most for item in self.items)


@dataclass(frozen=True)
class OptionSchema:
    options: Tuple[SchemaOption, ...]
    tricks: Tuple[Trick, ...]
    starting_items: StartingItems
    not_typed: Mapping[str, Tuple[Tuple[str, str], ...]]  # game -> ((setting, reason), ...)

    def of_game(self, game: str) -> Tuple[SchemaOption, ...]:
        return tuple(option for option in self.options if option.game == game)

    def trick_tags(self) -> FrozenSet[str]:
        return frozenset(trick.tag for trick in self.tricks)


def _choice_of(raw: Mapping[str, Any]) -> Choice:
    return Choice(raw["name"], raw["label"], raw["value"])


def _option_of(game: str, raw: Mapping[str, Any]) -> SchemaOption:
    span = raw.get("range", {})
    return SchemaOption(
        key=raw["key"], game=game, cvar=raw["cvar"], name=raw["name"], description=raw["description"],
        group=raw["group"], kind=raw["kind"], default=raw["default"],
        choices=tuple(_choice_of(c) for c in raw.get("choices", ())),
        first=span.get("first", 0), last=span.get("last", 0), step=span.get("step", 1),
        cvar_first=span.get("cvarFirst", 0))


def _trick_of(raw: Mapping[str, Any]) -> Trick:
    return Trick(raw["tag"], raw["name"], raw["area"], raw["quest"], tuple(raw["difficulty"]), raw["description"])


def _starting_items_of(raw: Mapping[str, Any]) -> StartingItems:
    return StartingItems(
        default_list=tuple(raw["default"]),
        items=tuple(StartingItem(i["key"], i["label"], i["category"], i["max"]) for i in raw["items"]))


def parse_schema(document: Mapping[str, Any]) -> OptionSchema:
    if document.get("version") != SCHEMA_VERSION:
        raise ValueError(f"options_schema.json is version {document.get('version')}, this apworld reads "
                         f"{SCHEMA_VERSION}")
    options: List[SchemaOption] = []
    for game in (OOT, MM):
        options.extend(_option_of(game, raw) for raw in document[game]["options"])
    return OptionSchema(
        options=tuple(options),
        tricks=tuple(_trick_of(raw) for raw in document[OOT]["tricks"]),
        starting_items=_starting_items_of(document[MM]["startingItems"]),
        not_typed={game: tuple((e["setting"], e["reason"]) for e in document[game]["notTyped"]) for game in (OOT, MM)})


@functools.lru_cache(maxsize=None)
def option_schema() -> OptionSchema:
    return parse_schema(json.loads(pkgutil.get_data(__package__, SCHEMA_FILE).decode("utf-8")))


def starting_items_list(counts: Mapping[str, int], schema: OptionSchema = None) -> List[str]:
    """The starting items as the game's list. The game's own kit comes first, in the order the game lists it, so the
    default asks for exactly the list the game starts with (the order is part of a seed's hash); the rest follow in the
    menu's order. A name the menu does not offer, or more of an item than it lets a player add, is a ValueError."""
    schema = schema or option_schema()
    known = {item.key for item in schema.starting_items.items}
    unknown = sorted(set(counts) - known)
    if unknown:
        raise ValueError(f"{MM_STARTING_ITEMS_KEY}: {', '.join(unknown)} is not a starting item")
    remaining: Dict[str, int] = {}
    for item in schema.starting_items.items:
        count = int(counts.get(item.key, 0))
        if count > item.most:
            raise ValueError(f"{MM_STARTING_ITEMS_KEY}: {item.key} ({item.label}) can be added up to {item.most} times, "
                             f"not {count}")
        remaining[item.key] = max(count, 0)
    listed: List[str] = []
    for key in schema.starting_items.default_list:
        if remaining.get(key, 0) > 0:
            listed.append(key)
            remaining[key] -= 1
    for item in schema.starting_items.items:
        listed.extend([item.key] * remaining[item.key])
    return listed


def typed_settings(game: str, values: Mapping[str, Any], schema: OptionSchema = None) -> Dict[str, Any]:
    """A game's `settings` block for the oracle from the typed options' values ({option key: Archipelago value}).

    Only what differs from the game's default is written: an untouched slot asks for exactly what an empty block asks
    for. The one exception is Majora's Mask's starting items, when the values hold them: the list is always sent, so the
    oracle never keeps the list an earlier run left in its configuration. The raw `*_settings` blocks are applied over
    this by the caller."""
    schema = schema or option_schema()
    block: Dict[str, Any] = {option.cvar: option.to_cvar(values[option.key]) for option in schema.of_game(game)
                             if values[option.key] != option.default}
    if game == MM and MM_STARTING_ITEMS_KEY in values:
        block[STARTING_ITEMS_SETTING] = starting_items_list(values[MM_STARTING_ITEMS_KEY], schema)
    return block


def settings_block(game: str, values: Mapping[str, int], raw: Mapping[str, Any], schema: OptionSchema = None
                   ) -> Dict[str, Any]:
    """A game's `settings` block: the typed options' settings, with the raw block's entries over them."""
    return {**typed_settings(game, values, schema), **raw}
