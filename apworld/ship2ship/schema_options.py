"""The typed options: one Archipelago option per randomizer setting of both games, built at import from
data/options_schema.json (see option_schema.py), so Archipelago's own options creator, its YAML template and the
WebHost list every setting with its real values.

A toggle is a Toggle, a setting with named values a Choice, a count or number a Range. A choice's value is the number
the game stores, so Archipelago's value is the game's. Each option's default is the game's default.
"""
import sys
from dataclasses import make_dataclass
from typing import Any, Dict, List, Tuple, Type

from Options import Choice, Option, OptionGroup, Range, Toggle

from .option_schema import KIND_CHOICE, KIND_RANGE, KIND_TOGGLE, OptionSchema, SchemaOption

STEP_NOTE = "Values move in steps of {step}; a number between two steps counts as the step below it."


def _class_name(key: str) -> str:
    return "".join(part.capitalize() for part in key.split("_"))


def _doc(option: SchemaOption) -> str:
    text = option.description or option.name
    if option.kind == KIND_RANGE and option.step != 1:
        text = f"{text}\n\n{STEP_NOTE.format(step=option.step)}"
    return text


def _attributes(option: SchemaOption) -> Dict[str, Any]:
    attributes: Dict[str, Any] = {"__doc__": _doc(option), "__module__": __name__, "display_name": option.name,
                                  "default": option.default}
    if option.kind == KIND_CHOICE:
        attributes.update({f"option_{choice.name}": choice.value for choice in option.choices})
    if option.kind == KIND_RANGE:
        attributes.update({"range_start": option.first, "range_end": option.last})
    return attributes


def _base_of(option: SchemaOption) -> Type[Option]:
    return {KIND_TOGGLE: Toggle, KIND_CHOICE: Choice, KIND_RANGE: Range}[option.kind]


def option_class(option: SchemaOption) -> Type[Option]:
    """The option's class, also an attribute of this module so Archipelago can pickle what it makes from it."""
    base = _base_of(option)
    cls = type(base)(_class_name(option.key), (base,), _attributes(option))
    setattr(sys.modules[__name__], cls.__name__, cls)
    return cls


def option_classes(schema: OptionSchema) -> Dict[str, Type[Option]]:
    return {option.key: option_class(option) for option in schema.options}


def option_groups(schema: OptionSchema, classes: Dict[str, Type[Option]]) -> List[OptionGroup]:
    """One group per game and menu section, in the order the settings first appear."""
    by_group: Dict[str, List[Type[Option]]] = {}
    for option in schema.options:
        by_group.setdefault(option.group, []).append(classes[option.key])
    return [OptionGroup(name, members, start_collapsed=True) for name, members in by_group.items()]


def with_schema_options(base: type, classes: Dict[str, Type[Option]]) -> type:
    """`base` (a dataclass of options) plus one field per typed option."""
    fields: List[Tuple[str, type]] = [(key, option) for key, option in classes.items()]
    return make_dataclass(base.__name__, fields, bases=(base,))
