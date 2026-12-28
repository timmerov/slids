/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
bottom two runoff electoral method.
*/

import slids.string;
import slids.vector;
import bottom_two_runoff;
import method;
import runner;
import settings;
alias slids;

/*
eliminate the pairwise loser between the two candidates with
the fewest first place votes.
recount first place votes.
*/
ElectoralMethod : BottomTwoRunoffMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /* vote counts for each candidate. */
        Vector<int> votes;
        votes.reserve(ncandidates);
        votes.resize(ncandidates);

        /* track eliminated candidates. */
        eliminated = 0;
        bit = 0;

        /* n-1 rounds. */
        for (round : 0..(ncandidates-1)) {
            /* clear the vote counts. */
            for (p^ : votes) {
                p^ = 0;
            }

            /* count first place votes. */
            eligible = ~eliminated;
            for (it : bloc_map^) {
                for (i : 0..ncandidates) {
                    which = it^.rankings_[i];
                    bit = 1 << which;
                    if (eligible & bit) {
                        votes[which] += it^.bloc_.size_;
                        break;
                    }
                }
            }

            /* find the candidate with the fewest votes. */
            a = -1;
            min int = 0x7FFFFFFF;
            for (c : 0..ncandidates) {
                bit = 1 << c;
                if (eliminated & bit) {
                    continue;
                }
                count = votes[c];
                if (min >= count) {
                    a = c;
                    min = count;
                }
            }

            /* find the candidate with the second fewest votes. */
            b = -1;
            min = 0x7FFFFFFF;
            for (c : 0..ncandidates) {
                bit = 1 << c;
                if (eliminated & bit) {
                    continue;
                }
                if (c == a) {
                    continue;
                }
                count = votes[c];
                if (min >= count) {
                    b = c;
                    min = count;
                }
            }

            /* eliminate the pairwise loser. */
            awins = g_runner.pairwise_.is_winner(a, b);
            if (awins) {
                bit = 1 << b;
            } else {
                bit = 1 << a;
            }
            eliminated |= bit;
        }

        /* find the remaining candidate. */
        eligible = ~eliminated;
        winner_ = -1;
        for (c : 0..ncandidates) {
            bit = 1 << c;
            if (eligible & bit) {
                winner_ = c;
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
