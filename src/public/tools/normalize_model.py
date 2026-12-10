"""Build a versioned custom MDL using an installed stock player's skeleton and animations."""

import argparse
from pathlib import Path

from approve_model import NAME, bundle_sha256
from goldsrc_retarget import Mdl, prepare_model


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, type=Path, help="Installed cstrike with stock and custom MDLs")
    parser.add_argument("--out", required=True, type=Path, help="Destination cstrike, local or staging")
    parser.add_argument("model")
    parser.add_argument("alias", help="New model name, for example mysoldier_hb1")
    args = parser.parse_args()
    if (not NAME.fullmatch(args.model) or not NAME.fullmatch(args.alias) or
            args.model.casefold() == args.alias.casefold() or len(args.alias) > 59):
        parser.error("use simple, distinct model names, and an alias of at most 59 characters")
    donor = args.game / "models/player" / args.model / f"{args.model}.mdl"
    destination = args.out / "models/player" / args.alias / f"{args.alias}.mdl"
    try:
        custom = Mdl(donor.read_bytes())
        ref = Mdl((args.game / "models/player.mdl").read_bytes())
        normalized = prepare_model(custom, ref, args.alias)
        destination.parent.mkdir(parents=True, exist_ok=True)
        with destination.open("xb") as stream:
            stream.write(normalized.data)
        print(f"{args.alias} {bundle_sha256(args.out, args.alias)}")
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
