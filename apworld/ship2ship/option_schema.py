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

from .tables import MM, OOT

SCHEMA_VERSION = 1
SCHEMA_FILE = "data/options_schema.json"

KIND_TOGGLE = "toggle"
KIND_CHOICE = "choice"
KIND_RANGE = "range"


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
class OptionSchema:
    options: Tuple[SchemaOption, ...]
    tricks: Tuple[Trick, ...]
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
        not_typed={game: tuple((e["setting"], e["reason"]) for e in document[game]["notTyped"]) for game in (OOT, MM)})


@functools.lru_cache(maxsize=None)
def option_schema() -> OptionSchema:
    return parse_schema(json.loads(pkgutil.get_data(__package__, SCHEMA_FILE).decode("utf-8")))


def typed_settings(game: str, values: Mapping[str, int], schema: OptionSchema = None) -> Dict[str, int]:
    """A game's `settings` block for the oracle from the typed options' values ({option key: Archipelago value}).

    Only what differs from the game's default is written: an untouched slot asks for exactly what an empty block asks
    for. The raw `*_settings` blocks are applied over this by the caller."""
    schema = schema or option_schema()
    return {option.cvar: option.to_cvar(values[option.key]) for option in schema.of_game(game)
            if values[option.key] != option.default}


def settings_block(game: str, values: Mapping[str, int], raw: Mapping[str, Any], schema: OptionSchema = None
                   ) -> Dict[str, Any]:
    """A game's `settings` block: the typed options' settings, with the raw block's entries over them."""
    return {**typed_settings(game, values, schema), **raw}
