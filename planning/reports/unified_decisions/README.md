# Unified economic decisions: validation in progress

The first completed tuning pair used `2df4a6e`, seed 4243, the full 81-tile
normal world and 100 turns in separate active/off processes. Source was frozen
and initial fingerprints matched. Both completed without currency violations.

**This revision failed validation.** Its results are retained here rather than
treated as a successful release:

| Measure | Active | Off |
| --- | ---: | ---: |
| End population | 602 | 606 |
| Starvation deaths | 500 | 496 |
| Underfed person-turns | 33,228 | 32,527 |
| Output index at common initial quotes, equal weight per currency | 0.9692 | 1.0000 |
| CNY recorded commercial operating result | 1,704.18 | 1,020.82 |
| JPY recorded commercial operating result | 3,210.73 | 2,938.25 |
| USD recorded commercial operating result | −528.88 | 14.73 |

Raw observations: `/private/tmp/unified-v2-active-4243` and
`/private/tmp/unified-v2-off-4243`. They are local raw data, not committed logs.
This pair is a tuning run, not a held-out result or a test of later source.

The run exposed thousands of commercial-company `INCORPORATE_FIRM` decisions,
and almost exclusively pause instructions from the experimental planner. The
subsequent implementation separates private owners, commercial firms and public
spending; requires seeking workers and unmet demand for speculative startups;
and compares dated workforce reductions rather than fixed staffing for the
whole horizon. Separate regression fixtures exposed excessive refinancing from
negative net worth and incorrectly dated loan journal entries; these are also
fixed after this pair.

## Declared release measurements

`scripts/compare_economic_campaigns.py` requires identical initial fingerprints,
flags, seed, topology and source signature, and 100 source-stable complete turns.
It compares recorded operating surplus, production at common initial local
quotes, population, starvation, underfed person-turns and currency violations.
Amounts remain separate by currency. Relative indices weight currencies equally.
The operating-result change is normalized by baseline sales volume; normalizing
by near-zero baseline net profit produced misleadingly huge percentage changes
in the first diagnostic. This measurement correction does not turn that failed
pair into a pass. Both the individual currency amounts and household outcomes
remain visible.

The final comparison must use later frozen source and multiple seeds. A result
may have tradeoffs; failed gates and losing cases must remain in the report.
Recorded operating surplus is still incomplete accounting, not audited net
worth, and common-price output includes intermediate goods. Passing the focused
test suites alone does not satisfy the performance requirement.
