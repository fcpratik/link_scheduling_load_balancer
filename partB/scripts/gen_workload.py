#!/usr/bin/env python3
"""Generate the experiment workload (A27).

One directory covers both axes at once:

  size axis   (separates FCFS / SJF / RR):
    small_short_*   ~1 KB     short lines (60-80 bytes)
    medium_short_*  ~30 KB    short lines
    large_short_*   ~150 KB   short lines

  line-length axis (separates RR / DRR):
    large_long_*    ~150 KB   lines ~16 KB each, i.e. longer than the
                              quantum Q = 8192 used in the experiments.

Filenames carry their class as a prefix so the analysis can bucket by size
class and pick out the long-line files for the RR-vs-DRR comparison (A29).
Line lengths include the terminating '\\n' (A7). Content is deterministic
given --seed so runs are reproducible.
"""
import argparse
import os
import random
import string

ALPHABET = string.ascii_letters + string.digits + " "


def make_line(rng, length):
    # length includes the trailing newline.
    body = "".join(rng.choice(ALPHABET) for _ in range(max(1, length - 1)))
    return body + "\n"


def short_line_file(rng, target_bytes):
    out = []
    total = 0
    while total < target_bytes:
        ln = make_line(rng, rng.randint(60, 80))
        out.append(ln)
        total += len(ln)
    return "".join(out)


def long_line_file(rng, target_bytes, line_len):
    out = []
    total = 0
    while total < target_bytes:
        ln = make_line(rng, line_len)
        out.append(ln)
        total += len(ln)
    return "".join(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("outdir")
    ap.add_argument("--seed", type=int, default=1234)
    ap.add_argument("--small", type=int, default=8)
    ap.add_argument("--medium", type=int, default=6)
    ap.add_argument("--large", type=int, default=4)
    ap.add_argument("--longline", type=int, default=2)
    args = ap.parse_args()

    rng = random.Random(args.seed)
    os.makedirs(args.outdir, exist_ok=True)

    def write(name, data):
        with open(os.path.join(args.outdir, name), "w") as f:
            f.write(data)

    for i in range(args.small):
        write(f"small_short_{i:02d}.txt", short_line_file(rng, 1024))
    for i in range(args.medium):
        write(f"medium_short_{i:02d}.txt", short_line_file(rng, 30 * 1024))
    for i in range(args.large):
        write(f"large_short_{i:02d}.txt", short_line_file(rng, 150 * 1024))
    for i in range(args.longline):
        # Lines of ~16 KB, longer than Q = 8192.
        write(f"large_long_{i:02d}.txt", long_line_file(rng, 150 * 1024, 16000))

    n = args.small + args.medium + args.large + args.longline
    print(f"wrote {n} files to {args.outdir}")


if __name__ == "__main__":
    main()
