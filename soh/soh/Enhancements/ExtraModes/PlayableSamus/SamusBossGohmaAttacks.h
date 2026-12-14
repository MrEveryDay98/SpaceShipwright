#pragma once

struct BossGoma;

// Whether she's stalking Samus across the ceiling before a slam, so an eye hit knocks her down as it does up there.
[[nodiscard]] bool SamusBossGohmaAttacks_IsStalkingOnCeiling(const BossGoma& gohma);
