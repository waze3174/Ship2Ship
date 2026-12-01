"""Write Ship2Ship.yaml, the player template of the Ship2Ship apworld, with Archipelago's own template generator
(Options.generate_yaml_templates).

The apworld must already be in the checkout's custom_worlds/ folder, as the Archipelago steps of the Linux workflow
leave it. Only Ship2Ship's template is written: every other world is taken out of the generator's list first, so a
world that fails to import or to render cannot stop it. A missing or empty template is an error.

  make_yaml_template.py --ap-root archipelago-core --out ap-build/Ship2Ship.yaml
"""
import argparse
import os
import pathlib
import sys
import tempfile

GAME_NAME = "Ship2Ship"
TEMPLATE_FILE = f"{GAME_NAME}.yaml"
GAME_LINE = f"game: {GAME_NAME}"


def ship2ship_template(ap_root):
    """The bytes of the template Archipelago writes for the Ship2Ship world."""
    os.environ["SKIP_REQUIREMENTS_UPDATE"] = "1"
    sys.path.insert(0, str(ap_root))
    os.chdir(ap_root)
    import Options  # noqa: E402  (Archipelago's, importable only once its root is on the path)
    from worlds import AutoWorldRegister  # noqa: E402

    world = AutoWorldRegister.world_types.get(GAME_NAME)
    if world is None:
        raise SystemExit(f"{GAME_NAME} is not a registered world: is the apworld in {ap_root}/custom_worlds?")
    AutoWorldRegister.world_types = {GAME_NAME: world}
    with tempfile.TemporaryDirectory() as folder:
        Options.generate_yaml_templates(folder)
        return (pathlib.Path(folder) / TEMPLATE_FILE).read_bytes()


def checked(template):
    if not template.strip():
        raise SystemExit(f"{TEMPLATE_FILE} is empty")
    if GAME_LINE not in template.decode("utf-8-sig"):
        raise SystemExit(f"{TEMPLATE_FILE} does not hold the line '{GAME_LINE}'")
    return template


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ap-root", type=pathlib.Path, required=True)
    parser.add_argument("--out", type=pathlib.Path, required=True)
    args = parser.parse_args()
    out = args.out.resolve()
    template = checked(ship2ship_template(args.ap_root.resolve()))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(template)
    print(f"{out}: {len(template)} bytes")


if __name__ == "__main__":
    main()
