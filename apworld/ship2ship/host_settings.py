import os

import settings


class Ship2ShipSettings(settings.Group):
    """Ship2Ship generation settings"""

    class ComboRandoPath(settings.OptionalUserFilePath):
        """Optional. Leave empty: generating uses the comborando bundled in the apworld. Set it to the comborando
        (comborando.exe on Windows) of a Ship2Ship install to use that one instead, or to generate on a system the
        apworld has no generator for. It must sit next to the game libraries it ships with."""
        description = "Ship2Ship comborando"
        is_exe = True

        @classmethod
        def validate(cls, path: str) -> None:
            # An unset path resolves to Archipelago's own folder, which settings validates before we can say it is unset.
            if os.path.isdir(path):
                return
            super().validate(path)

    comborando_path: ComboRandoPath = ComboRandoPath("")


def unset_comborando_path() -> str:
    """What comborando_path resolves to while host.yaml leaves it empty."""
    return Ship2ShipSettings.ComboRandoPath("").resolve()
