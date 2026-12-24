# Step 0: Linux baseline (optional)

Run a real program under the TSan that already works, to learn how many races there are and which suppressions it needs.
It also gives reports to compare Windows' with later.

## Do

1. On WSL2 or a Linux machine, run KPP-Factorio's tests: `kpp factorio-test debug-tsan --target linux` builds them from
   Windows (the command in its `build.kpp`). Use its `tsan-suppressions` file through `TSAN_OPTIONS`.
2. Sort the reports: real race, suppressed, or uninstrumented C library.
3. Record time and memory beside a plain debug run.

## Done when

The counts are in `findings.md`, and the decision whether to go on takes them into account.
