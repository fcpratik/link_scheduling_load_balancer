# Part A experiment summary

Q = 8192 bytes, N = 2000 requests/run, 20 seed files excluded.

## Per-run (A28)

| run | server_threads | waiting p50 (ms) | waiting p99 (ms) | throughput (req/s) | A14 fired |
|---|---|---|---|---|---|
| fcfs | 4 | 0.1446 | 1.6658 | 10313 | 0 |
| sjf | 4 | 0.0971 | 3.5903 | 8655 | 0 |
| rr | 4 | 0.0475 | 0.1662 | 8169 | 1100 |
| drr | 4 | 0.0468 | 0.1841 | 7342 | 0 |
| fcfs_st1 | 1 | 1.7685 | 5.3379 | 3786 | 0 |
| rr_st1 | 1 | 0.2582 | 0.6481 | 3220 | 1120 |
| rr_repeat | 4 | 0.0406 | 0.1657 | 8381 | 1100 |
| drr_repeat | 4 | 0.0426 | 0.1660 | 8049 | 0 |

## Normalised slowdown, median ns/byte (A21, reference config)

| policy | small | medium | large |
|---|---|---|---|
| fcfs | 208.98 | 14.81 | 2.83 |
| sjf | 131.60 | 14.30 | 8.81 |
| rr | 120.84 | 17.26 | 8.87 |
| drr | 124.70 | 17.21 | 10.00 |

## Normalised slowdown, p99 ns/byte (A21, reference config)

| policy | small | medium | large |
|---|---|---|---|
| fcfs | 2008.90 | 64.36 | 26.27 |
| sjf | 1063.15 | 57.03 | 36.16 |
| rr | 261.90 | 44.14 | 35.07 |
| drr | 291.34 | 44.21 | 38.92 |

## RR vs DRR (A29)

Large now includes the long-line files; the long-line subset is reported separately below.

| class | rr forfeited | drr forfeited |
|---|---|---|
| small | 0 | 0 |
| medium | 27830 | 0 |
| large | 129833 | 0 |
| long-line subset | 0 | 0 |

A14 fired: rr = 1100, drr = 0

## Long-line slowdown, median ns/byte (A28 repeat pair)

| policy | reference run | repeat run |
|---|---|---|
| rr | 5.23 | 4.73 |
| drr | 7.49 | 6.31 |
