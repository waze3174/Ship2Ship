from dataclasses import dataclass

from Options import Choice, OptionCounter, OptionDict, OptionGroup, OptionSet, PerGameCommonOptions, Range
from Options import StartInventoryPool, Toggle
from Options import Visibility

from .option_schema import option_schema
from .schema_options import option_classes, option_groups, with_schema_options
from .tables import CROSS_ENTRANCE_KEYS, MM_ENTRANCE_KEYS, static_tables

SHARED_ITEM_KEYS = tuple(static_tables().shared_families)  # the keys of combo/rando/SharedItems.h
MAX_TRIFORCE_PIECES = 100  # kMaxComboTriforcePieces


class Games(Choice):
    """Which games are in the slot. Both games share one world: items found in one can open the other.

    Only both is supported for now."""
    display_name = "Games"
    option_both = 0
    default = 0


class StartingGame(Choice):
    """Which game the slot's file starts in.

    ocarina_of_time: the file starts in Hyrule, and Termina opens through the Lost Woods link or the Mask Shop.
    majoras_mask: the file starts in South Clock Town; the logic and the item pool follow from that start.
    random: one of the two, drawn by Archipelago from the multiworld's seed (every Choice option accepts it)."""
    display_name = "Starting Game"
    option_ocarina_of_time = 0
    option_majoras_mask = 1
    default = 0


class Goal(Choice):
    """How the slot is won.

    bosses: defeat Ganon in Ocarina of Time and Majora in Majora's Mask.
    triforce_hunt: collect the required Triforce Pieces, found in either game."""
    display_name = "Goal"
    option_bosses = 0
    option_triforce_hunt = 1
    default = 0


class TriforcePiecesRequired(Range):
    """Triforce Hunt: how many pieces win the game."""
    display_name = "Triforce Pieces Required"
    range_start = 1
    range_end = MAX_TRIFORCE_PIECES
    default = 10


class TriforcePiecesTotal(Range):
    """Triforce Hunt: how many pieces are in the item pool. Never fewer than the pieces required."""
    display_name = "Triforce Pieces in the Pool"
    range_start = 1
    range_end = MAX_TRIFORCE_PIECES
    default = 14


class SharedItems(OptionSet):
    """Item families that count in both games: one copy found in either game is owned in both.

    Keys: bows, bombBags, bombchuBags, magic, wallets, hookshot, fireArrows, iceArrows, lightArrows, lens, eponasSong,
    songOfStorms, goronMask, zoraMask, keatonMask, bunnyHood, maskOfTruth, songOfSoaring, minuetOfForest,
    boleroOfFire, serenadeOfWater, requiemOfSpirit, nocturneOfShadow, preludeOfLight, bottles, ocarina, songOfTime."""
    display_name = "Shared Items"
    valid_keys = frozenset(SHARED_ITEM_KEYS)


class UnifiedInventory(Toggle):
    """Every shared item family is shared, and whatever Majora's Mask starts with, Ocarina of Time starts with too."""
    display_name = "Unified Inventory"


class FormLogicCredit(Toggle):
    """The logic counts the forms Link takes in the other game (masks in Hyrule, adult Link in Termina)."""
    display_name = "Form Logic Credit"


class LostWoodsLink(Toggle):
    """The Lost Woods connects Hyrule and Termina, so the logic can cross between the games there."""
    display_name = "Lost Woods Link"
    default = 1


class MmEntrances(OptionSet):
    """Majora's Mask entrance shuffle. Keys: overworld, interior, dungeon, decoupled, mixed."""
    display_name = "Majora's Mask Entrance Shuffle"
    valid_keys = frozenset(MM_ENTRANCE_KEYS)


class CrossEntrances(OptionSet):
    """Entrances that swap between the games. Keys: overworld, interior, dungeon."""
    display_name = "Cross-Game Entrance Shuffle"
    valid_keys = frozenset(CROSS_ENTRANCE_KEYS)


class CrossEntrancePercent(Range):
    """How much of each chosen cross-game entrance pool is swapped."""
    display_name = "Cross-Game Entrance Percent"
    range_start = 0
    range_end = 100
    default = 50


class OotSettings(OptionDict):
    """Advanced: Ocarina of Time randomizer settings as the keys Ship2Ship's seed files store them (for example
    gRandoSettings.ShuffleCows: 1), applied over the typed oot_ options, which cover every setting that holds a
    number. Anything left out stays as the typed options say.

    The seed file a game made in Ship2Ship (Combo > Randomizer) lists every setting in its "oot" > "settings" block.
    Values are whole numbers or text. OoT No Logic is not supported."""
    display_name = "Ocarina of Time Settings"
    visibility = Visibility.template | Visibility.complex_ui | Visibility.spoiler  # not in the options creator


class MmSettings(OptionDict):
    """Advanced: Majora's Mask randomizer settings as the keys Ship2Ship's seed files store them (for example
    gRando.Options.RO_ACCESS_DUNGEONS: 1), applied over the typed mm_ options, which cover every setting that holds a
    number. Anything left out stays as the typed options say.

    Copy entries from the "mm" > "settings" block of a seed file made in Ship2Ship, as for the Ocarina of Time
    settings. Values are whole numbers or text, so leave out entries whose value is a list."""
    display_name = "Majora's Mask Settings"
    visibility = Visibility.template | Visibility.complex_ui | Visibility.spoiler  # not in the options creator


class MmStartingItems(OptionCounter):
    """Majora's Mask: the items the file starts with, as {item: how many}. The default is the game's own kit (the
    sword, the Hero's Shield, the Ocarina of Time and the Song of Time). Leave the option out to start with that kit;
    an empty one ({}) starts with nothing.

    An item is named as the game's config stores it, for example RI_OCARINA, and a count may not pass what the game's
    menu lets a player add (a progressive sword up to 3, most items 1). The list of items is starting_items_en.md in the
    apworld's guide. What shuffling the clock, the keys and the like start with is decided by their own options."""
    display_name = "Majora's Mask Starting Items"
    default = dict(option_schema().starting_items.default)
    valid_keys = frozenset(item.key for item in option_schema().starting_items.items)
    min = 0
    max = option_schema().starting_items.most_of_any()
    cull_zeroes = True


class OotTricks(OptionSet):
    """Ocarina of Time logic tricks to allow, by their stable name tags (for example VisCol): the entries of the
    "oot" > "enabledTricks" list of a seed file made in Ship2Ship with those tricks turned on. The game's trick menu
    names every one, and so does the tricks list (tricks_en.md) in the apworld's guide."""
    display_name = "Ocarina of Time Tricks"
    valid_keys = option_schema().trick_tags()


@dataclass
class Ship2ShipOptions(PerGameCommonOptions):
    games: Games
    starting_game: StartingGame
    goal: Goal
    triforce_pieces_required: TriforcePiecesRequired
    triforce_pieces_total: TriforcePiecesTotal
    shared_items: SharedItems
    unified_inventory: UnifiedInventory
    form_logic_credit: FormLogicCredit
    lost_woods_link: LostWoodsLink
    mm_entrances: MmEntrances
    cross_entrances: CrossEntrances
    cross_entrance_percent: CrossEntrancePercent
    oot_settings: OotSettings
    mm_settings: MmSettings
    oot_tricks: OotTricks
    mm_starting_items: MmStartingItems
    start_inventory_from_pool: StartInventoryPool


OPTION_GROUPS = [
    OptionGroup("Goal", [Goal, TriforcePiecesRequired, TriforcePiecesTotal]),
    OptionGroup("Both Games", [Games, StartingGame, SharedItems, UnifiedInventory, FormLogicCredit, LostWoodsLink]),
    OptionGroup("Entrances", [MmEntrances, CrossEntrances, CrossEntrancePercent]),
    OptionGroup("Game Settings", [OotSettings, MmSettings, OotTricks]),
    OptionGroup("MM: Starting Item List", [MmStartingItems]),
]


# One typed option per randomizer setting of both games (schema_options.py). They are added last so the options above
# keep their place in the template; the raw blocks above are applied over them.
SCHEMA_OPTION_CLASSES = option_classes(option_schema())
Ship2ShipOptions = with_schema_options(Ship2ShipOptions, SCHEMA_OPTION_CLASSES)
OPTION_GROUPS = [*OPTION_GROUPS, *option_groups(option_schema(), SCHEMA_OPTION_CLASSES)]
