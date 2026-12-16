"""Compare shader extraction manifests by the runtime's 16-digit code SHA-1 prefix."""
import argparse
import csv
import json
from pathlib import Path
import re


def rows(path, field):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        table = csv.DictReader(stream, delimiter="\t", quoting=csv.QUOTE_NONE)
        if field not in (table.fieldnames or []):
            raise ValueError(f"{path} lacks {field}")
        for row in table:
            key = row[field].lower()
            if not re.fullmatch("[0-9a-f]{16}", key):
                raise ValueError(f"{path}:{table.line_num} invalid code hash")
            yield key, row


def inventory(folder):
    result = {}
    for path in sorted(folder.glob("*/manifest.tsv")) + sorted(folder.glob("bf3*.tsv")):
        name = path.parent.name if path.name == "manifest.tsv" else path.stem
        if name in result:
            raise ValueError(f"duplicate archive {name}")
        result[name] = {key for key, _ in rows(path, "code_sha1_16")}
    if not result:
        raise ValueError(f"no archive manifests in {folder}")
    return result


def compare(left, right, cache=None, runtime=None):
    if left.keys() != right.keys():
        raise ValueError("unmatched archives: " + ", ".join(sorted(left.keys() ^ right.keys())))

    def counts(a, b):
        return dict(local=len(a), reference=len(b), common=len(a & b),
                    local_only=len(a - b), reference_only=len(b - a))

    a, b = set.union(*left.values()), set.union(*right.values())
    result = {"archives": {k: counts(left[k], right[k]) for k in sorted(left)},
              "unique": counts(a, b)}
    differences = {"local_only": a - b, "reference_only": b - a}
    if runtime:
        seen = {key for key, _ in rows(runtime, "code_sha1_16")}
        result["runtime"] = dict(seen=len(seen), in_local=len(seen & a), in_reference=len(seen & b),
                                 outside_both=len(seen - a - b))
        differences["runtime_only"] = seen - a - b
    if cache:
        status = {key: row["status"] for key, row in rows(cache / "results.tsv", "hash")}
        files = {path.stem.lower() for path in cache.glob("*.spv")}
        ok = {key for key, value in status.items() if value in ("ok", "ok-retry")}
        installed = files & ok
        # Setup installs successful rows only. Its stage directories also
        # retain failed attempts, including retries fixed by newer builds.
        rejected = status.keys() - ok
        for path in (cache.parent / "stage").glob("*/out/results.tsv"):
            rejected.update(key for key, row in rows(path, "hash")
                            if row["status"] not in ("ok", "ok-retry"))
        result["cache"] = dict(installed=len(installed), failed=len(rejected - installed),
                               recovered=len(rejected & installed),
                               missing_file=len(ok - files), unindexed=len(files - status.keys()),
                               outside_both=len(installed - a - b))
        differences.update(failed=rejected - installed, recovered=rejected & installed, missing_local=a - installed,
                           missing_reference=b - installed, outside_both=installed - a - b)
        if runtime:
            differences["missing_runtime"] = seen - installed
    result["difference_counts"] = {k: len(v) for k, v in differences.items()}
    return result, differences


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("local", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--cache", type=Path, help="local spirv folder with results.tsv")
    parser.add_argument("--runtime", type=Path, help="runtime missing/manifest.tsv")
    parser.add_argument("--details", type=Path, help="write private hash lists as JSON")
    args = parser.parse_args()
    result, diff = compare(inventory(args.local), inventory(args.reference), args.cache, args.runtime)
    if args.details:
        with args.details.open("x", encoding="utf-8") as out:
            json.dump({k: sorted(v) for k, v in diff.items()}, out, indent=2)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
