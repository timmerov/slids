/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
copeland electoral method.
*/

import slids.string;
import slids.vector;
import copeland;
import method;
import runner;
import settings;
alias slids;

/*
find the candidate with the most pairwise wins.
break ties with borda count among the tied candidates.
*/
ElectoralMethod : CopelandMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /* initialize number of wins for each candidate. */
        Vector<int> wins;
        wins.reserve(ncandidates);
        wins.resize(ncandidates);
        for (p^ : wins) {
            p^ = 0;
        }

        /* count head to head victories. */
        for (a : 0..(ncandidates-1)) {
            for (b : (a + 1)..ncandidates) {
                awins = g_runner.pairwise_.is_winner(a, b);
                if (awins) {
                    ++wins[a];
                } else {
                    ++wins[b];
                }
            }
        }

        /* find the copeland set with the most wins. */
        size = 0;
        set = 0;
        max = -1;
        winner_= -1;
        for (c : 0..ncandidates) {
            count = wins[c];
            if (count >= max) {
                if (count > max) {
                    size = 0;
                    set = 0;
                }
                ++size;
                set |= 1 << c;
                max = count;
                winner_ = c;
            }
        }

        /* break ties with borda count. */
        if (size > 1) {
            /* re-use wins. */
            for (p^ : wins) {
                p^ = 0;
            }

            /* for each voter bloc. */
            eliminated = ~set;
            for (it : bloc_map^) {
                bscore = 0;
                for (i : 0..ncandidates) {
                    which = it^.rankings_[i];
                    bit = 1 << which;
                    if (eliminated & bit) {
                        continue;
                    }
                    wins[which] += bscore * it^.bloc_.size_;
                    ++bscore;
                }
            }

            /* find the lowest score */
            winner_ = -1;
            min int = 0x7FFFFFFF;
            for (c : 0..ncandidates) {
                bit = 1 << c;
                if (eliminated & bit) {
                    continue;
                }
                count = wins[c];
                /* earlier wins ties. */
                if (min > count) {
                    winner_ = c;
                    min = count;
                }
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
