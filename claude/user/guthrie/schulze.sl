/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
schulze electoral method.
*/

import slids.algorithm;
import slids.string;
import slids.vector;
import schulze;
import method;
import runner;
import settings;
alias slids;

/*
schulze uses beatpaths to determine winners.
A>B scores A's votes.
A<B scores 0.
a beatpath for A>C is A>B and B>C.
the beatpath score is the minimum of A>B and B>C.
the A>C score may be raised to the beatpath score.
A wins if A's beatpath beats or ties all other candidates.
*/
ElectoralMethod : SchulzeMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;

        /* initialize beatpath for each pair of candidates. */
        Vector<int> beatpath;
        sz = ncandidates * ncandidates;
        beatpath.reserve(sz);
        beatpath.resize(sz);
        for (p^ : beatpath) {
            p^ = 0;
        }

        /* initialize to the winner's votes for.  */
        for (a : 0..ncandidates) {
            for (b : 0..ncandidates) {
                if (a == b) {
                    continue;
                }
                awins = g_runner.pairwise_.is_winner(a, b);
                if (awins) {
                    idx = a * ncandidates + b;
                    beatpath[idx] = g_runner.pairwise_.count(a, b);
                }
            }
        }

        /* follow beatpaths until there are no changes. */
        again = true;
        while (again) {
            again = false;
            for (a : 0..ncandidates) {
                for (b : 0..ncandidates) {
                    if (a == b) {
                        continue;
                    }
                    ab_idx = a * ncandidates + b;
                    ab_score = beatpath[ab_idx];
                    if (ab_score == 0) {
                        continue;
                    }
                    for (c : 0..ncandidates) {
                        if (a == c || b == c) {
                            continue;
                        }
                        bc_idx = b * ncandidates + c;
                        bc_score = beatpath[bc_idx];
                        if (bc_score == 0) {
                            continue;
                        }
                        path_score = math:min(ab_score, bc_score);
                        ac_idx = a * ncandidates + c;
                        ac_score = beatpath[ac_idx];
                        if (ac_score < path_score) {
                            again = true;
                            beatpath[ac_idx] = path_score;
                        }
                    }
                }
            }
        }

        /* the winner beats (or ties) all others. */
        winner_ = -1;
        for (a : 0..ncandidates) {
            is_winner = true;
            for (b : 0..ncandidates) {
                if (a == b) {
                    continue;
                }
                ab_idx = a * ncandidates + b;
                ba_idx = b * ncandidates + a;
                ab_score = beatpath[ab_idx];
                ba_score = beatpath[ba_idx];
                if (ab_score < ba_score) {
                    is_winner = false;
                    break;
                }
            }
            if (is_winner) {
                winner_ = a;
                break;
            }
        }

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;
    }

    /*
    analyze strategic voting.

    ==tsc== tbd
    */
    virtual void strategic_voting() {

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        LP lp;

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        villain = -1;
        min_minions = -1;
        hero = -1;
        min_angels = -1;

        for (a : 0..ncandidates) {
            if (a == winner_) {
                continue;
            }

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            a_beats_w = g_runner.pairwise_.is_winner(a, winner_);

            lp.reset();

            bloc_map;

            /* find a solution. */
            lp.solve();
            if (a_beats_w) {
                lp.solve_integral(min_angels);
            } else {
                lp.solve_integral(min_minions);
            }

            /* every solution is better. save it. */
            if (lp.get_state() == kSolvedIntegral) {
                if (a_beats_w) {
                    hero = a;
                    min_angels = lp.get_minimum();
                } else {
                    villain = a;
                    min_minions = lp.get_minimum();
                }
            }
        }

        /* save stats for villains. */
        if (villain >= 0) {
            namev = candidates^[villain].name_;
            println(String + " " + name_ + " (worse): " + namev + " needs " + min_minions
                + " strategic voters.");

            ++nvillains_;
            nminions_ += min_minions;

            cw = g_runner.condorcet_.winner_;
            if (cw >= 0 && cw == winner_) {
                ++ncondorcet_upsets_;
            }
        }

        /* save stats for heroes. */
        if (hero >= 0) {
            nameh = candidates^[hero].name_;
            println(String + " " + name_ + " (better): " + nameh + " needs " + min_angels
                + " strategic voters.");

            ++nheroes_;
            nangels_ += min_angels;
        }
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  A>W voters vote strategically.");
        }
    }
}
