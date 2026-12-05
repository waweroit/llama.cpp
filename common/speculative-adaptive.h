#pragma once

#include <algorithm>

// Adaptive draft depth controller for MTP speculative decoding (draft-mtp-adaptive).
//
// Hysteresis state machine: the depth climbs one step after N consecutive
// full-accept verifies and drops one step when accumulated miss pressure
// (sum of n_draft - n_accepted per round) reaches a depth-scaled budget.
// The depth stays within [floor, cap]; at the floor no pressure accumulates.
// See climb_threshold / drop_pressure for the per-depth constants.
struct common_speculative_adaptive {
    int n_cur   = 0; // current adaptive draft depth N
    int n_climb = 0; // consecutive verifies that accepted every drafted token
    int n_drop  = 0; // accumulated drop pressure: sum of (n_draft - n_accepted)

    // consecutive full accepts needed to climb one step from depth N; low at the
    // floor and at depth, high in the middle where acceptance is marginal
    static int climb_threshold(int depth) {
        switch (depth) {
            case 1: return 2;
            case 2: return 4;
            case 3: return 10; // hardened 3->4 barrier: keeps prose/reasoning pinned
            case 4: return 6;
            case 5: return 3;
            case 6: return 2;
            default: return 2; // depth >= 7
        }
    }

    // accumulated (n_draft - n_accepted) needed to drop one step from depth N;
    // scaled by depth, with a floor so shallow depths do not collapse too fast
    static int drop_pressure(int depth) {
        return std::max(depth * 5, 20);
    }

    // reset to the floor max(1, n_min_adaptive), bounded by the ceiling n_max;
    // the controller climbs from there once acceptance feedback arrives
    void reset(int n_max, int n_min_adaptive) {
        const int cap   = std::max(1, n_max);
        const int floor = std::max(1, n_min_adaptive);

        n_cur   = std::min(floor, cap);
        n_climb = 0;
        n_drop  = 0;
    }

    // feed one verification result: n_draft is the number of tokens this
    // implementation drafted, n_accepted the number the target accepted
    void update(int n_draft, int n_accepted, int n_max, int n_min_adaptive) {
        if (n_draft <= 0) {
            return;
        }

        const int cap   = std::max(1, n_max);
        const int floor = std::max(1, n_min_adaptive);

        if (n_accepted == n_draft) {
            n_drop = 0;

            // full acceptance: reset the drop pressure, accumulate the climb streak
            if (n_cur < cap && ++n_climb >= climb_threshold(n_cur)) {
                n_cur++;
                n_climb = 0;
            }
        } else {
            n_climb = 0;

            // any miss adds (n_draft - n_accepted) to the drop pressure; drop one
            // step when the accumulated pressure reaches the depth-scaled budget
            if (n_cur > floor) {
                n_drop += n_draft - n_accepted;
                if (n_drop >= drop_pressure(n_cur)) {
                    n_cur--;
                    n_drop = 0;
                }
            }
        }
    }
};

struct common_speculative_adaptive_2_4 {
    int probe_in = 3;
    bool draft_four = false;
    float extra_accepted = 0.0f;

    int limit() {
        if (draft_four) {
            return 4;
        }
        if (probe_in > 0) {
            --probe_in;
            return 2;
        }
        probe_in = 3;
        return 4;
    }

    void update(int n_cap, int n_draft, int n_accepted) {
        // A shorter context cap or a draft stopped before step 3 gives no feedback on the extra steps.
        if (n_cap != 4 || n_draft < 2) {
            return;
        }

        extra_accepted = 0.75f * extra_accepted + 0.25f * std::max(0, n_accepted - 2);
        draft_four = extra_accepted >= (draft_four ? 0.375f : 0.55f);
    }
};

struct common_speculative_adaptive_2_4_blocks {
    int n_cur = 2;
    int rounds_left = 24;
    int attempts = 0;
    int extra_accepted = 0;

    int limit() {
        if (rounds_left == 0) {
            // Measure for a full block before changing the verification batch size.
            const bool use_four = n_cur == 2 || (attempts >= 4 && 2 * extra_accepted >= attempts);
            n_cur = use_four ? 4 : 2;
            rounds_left = use_four ? 16 : 24;
            attempts = 0;
            extra_accepted = 0;
        }
        --rounds_left;
        return n_cur;
    }

    void update(int n_cap, int n_draft, int n_accepted) {
        if (n_cap == 4 && n_draft >= 2) {
            ++attempts;
            extra_accepted += std::max(0, n_accepted - 2);
        }
    }
};
