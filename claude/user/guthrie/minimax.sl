/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
minimax electoral method.
*/

import slids.algorithm;
import slids.string;
import slids.vector;
import minimax;
import method;
import runner;
import settings;
alias slids;

/*
find the candidate with the largest minimum number of pairwise votes for.
*/
ElectoralMethod : MinimaxMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;

        /* initialize number of votes for each candidate. */
        Vector<int> votes;
        votes.reserve(ncandidates);
        votes.resize(ncandidates);
        for (p^ : votes) {
            p^ = 0x7FFFFFFF;
        }

        /* find the minimum pairwise vote count for each candidate. */
        for (a : 0..ncandidates) {
            for (b : 0..ncandidates) {
                if (a == b) {
                    continue;
                }
                avotes = g_runner.pairwise_.count(a, b);
                votes[a] = math:min(votes[a], avotes);
            }
        }

        /* find the candidate with largest smallest vote count. */
        int max = -1;
        winner_ = -1;
        for (c : 0..ncandidates) {
            count = votes[c];
            if (max < count) {
                winner_ = c;
                max = count;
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
        bloc_map = ^g_runner.bloc_map_;

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        reset_hero_villain();

        for (a : 0..ncandidates) {
            if (a == winner_) {
                continue;
            }

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            is_hero_ = g_runner.pairwise_.is_winner(a, winner_);

            lp_.reset();

            bloc_map;

            /* find a solution. */
            solve_and_save_lp(a);
        }

        save_print_hero_villain_stats();
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  A>W voters vote strategically.");
        }
    }
}
