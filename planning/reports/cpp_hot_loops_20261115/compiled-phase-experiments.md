# Whole-phase C++ experiments

The experimental builder uses the installed Cython 3.2.9 to generate C++17 from
unchanged Python rules. Annotation-based conversions and type inference are
disabled. Fast-math and FMA contraction remain disabled. The import hook follows
normal dependency order, verifies source and binary hashes, and records which
compiled modules actually loaded. Generated files stay in `tmp`; these helpers
do not activate compilation in the application.

Agriculture alone averaged 1.424797 seconds over 32 turns. A combination of
agriculture, market, recording, labor choice and career transitions averaged
1.374289 seconds. Execution conditions varied substantially during this session,
and these numbers do not demonstrate a clear engine improvement over the
nearby native-kernel runs. The .1-second target remains unmet. Merely compiling
object-heavy code leaves dictionary access, boxing and Python object traffic;
the next retained conversions should remove that traffic through typed arrays.

Both experiments match all 678,928 canonical state objects and all 939,227
logical audit records. Agriculture passes 92 regression tests; the five-module
combination passes 133 tests, including checkpoint continuation into an ordinary
Python process. See the adjacent proof, timing and test files.

At midnight on November 16, 1,183 older tracked files and the temporary checkout's
Git link disappeared. The cause was not established. The branch and all commits
remained intact in the main repository. The Git link was repaired, and only
missing tracked files were restored from HEAD. There were no modifications to
existing tracked files; all three experimental helpers survived. The completed
five-module run recorded unchanged source/binary hashes before this incident.
The checkout subsequently had no tracked differences and retained all commits.
