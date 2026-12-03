# Test support headers

`QString`, `QRegularExpression` and `QVector` here are **minimal stand-ins for
Qt**, not reimplementations. They exist so `tests/viewer_effects_test.py` can
compile the real `src/viewer_effects.cpp` and drive its pure-text logic without
a Qt toolchain.

Only the surface that `viewer_effects.cpp` actually uses is present. If the
source starts using another Qt API, the test fails to compile — which is the
intended signal: add what is needed, do not reach for a real Qt dependency in
the test build.

The caution that matters: these stand-ins are close enough to test *our*
reasoning (word boundaries, case folding, longest-match, range checks) but they
are not Qt. Behaviour that depends on Qt's own semantics — `QString::toInt`
overflow rules, `QRegularExpression` backtracking — is not what these tests
claim to prove.
