/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
baldwin electoral method.
*/

import slids.string;
import slids.vector;
import baldwin;
import method;
import runner;
import settings;
alias slids;

/*
eliminate the candidate with the lowest borda count.
recalculate the borda counts.
repeat.
*/
ElectoralMethod : BaldwinMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /*
        borda counts for each candidate.
        technically, the anti-borda counts:
        0 for first place.
        N-1 for last place.
        */
        Vector<int> counts;
        counts.reserve(ncandidates);
        counts.resize(ncandidates);

        /* track the eliminated candidates. */
        eliminated = 0;

        /* n-1 rounds. */
        for (round : 0..(ncandidates-1)) {
            /* clear counts. */
            for (p^ : counts) {
                p^ = 0;
            }

            /* for each voter bloc. */
            for (it : bloc_map^) {
                bscore = 0;
                for (i : 0..ncandidates) {
                    which = it^.rankings_[i];
                    bit = 1 << which;
                    if (eliminated & bit) {
                        continue;
                    }
                    counts[which] += bscore * it^.bloc_.size_;
                    ++bscore;
                }
            }

            /* find the highest count. */
            loser = -1;
            max = -1;
            for (c : 0..ncandidates) {
                /*
                the earlier candidate wins ties.
                the later candidate is eliminated.
                */
                count = counts[c];
                if (max <= count) {
                    loser = c;
                    max = count;
                }
            }

            /* eliminate them. */
            bit = 1 << loser;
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

    A needs to create an A>B>W>A cycle.
    where A>B and W>A head to head.
    some AWB need to vote ABW.
    this may change votes for XvB.
    but they are harmless.
    they can only help B.
    B can never be the condorcet winner.

    nit: we need to make W lose to B without making B the condorcet winner.
    the algorithm does that.
    it doesn't require A to be in the cycle.
    nor does it need to.
    the cycle thinking is a mental shortcut.
    */
    virtual void strategic_voting() {

        /*
        abort if there is already a cycle.

        ==tsc==
        can a hero/villain break a cycle?
        */
        if (winner_ < 0) {
            return;
        }

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain candidate.
        */
        villain = -1;
        min_minions = -1;

        for (a : 0..ncandidates) {
            if (a == winner_) {
                continue;
            }

            /* W is the condorcet winner: W>A pairwise. */

            /* find a B minions can push ahead of W. */
            for (b : 0..ncandidates) {
                /* B cannot be A W or beat A head to head. */
                if (b == winner_) {
                    continue;
                }
                if (b == a) {
                    continue;
                }
                b_beats_a = g_runner.pairwise_.is_winner(b, a);
                if (b_beats_a) {
                    continue;
                }

                /* count BvW votes. */
                bvotes = 0;
                wvotes = 0;
                for (it : bloc_map^) {
                    for (which : it^.rankings_) {
                        if (which == b) {
                            bvotes += it^.bloc_.size_;
                            break;
                        }
                        if (which == winner_) {
                            wvotes += it^.bloc_.size_;
                            break;
                        }
                    }
                }

                /* W is the condorcet winner: W>A pairwise. */

                /* count AWB minions. */
                minions = 0;
                for (it : bloc_map^) {
                    arank = 0;
                    brank = 0;
                    wrank = 0;
                    for (i : 0..ncandidates) {
                        which = it^.rankings_[i];
                        if (which == a) {
                            arank = i;
                        } else if (which == b) {
                            brank = i;
                        } else if (which == winner_) {
                            wrank = i;
                        }
                    }
                    if (arank < wrank && wrank < brank) {
                        minions += it^.bloc_.size_;
                    }
                }

                /*
                find the margin of victory.
                W can lose this many votes and still beat B.
                */
                margin = victory_margin(winner_, b, wvotes, bvotes);
                required = margin/2 + 1;

                /* not enough minions. */
                if (minions < required) {
                    continue;
                }

                /* we have a villian. */
                if (min_minions < 0 || min_minions > required) {
                    villain = a;
                    min_minions = required;
                }
            }
        }

        /* no villain. */
        if (villain < 0) {
            return;
        }

        namev = candidates^[villain].name_;
        println(String + " " + name_ + " (worse): " + namev + " needs " + min_minions
            + " voters to vote strategically.");

        ++nvillains_;
        nminions_ += min_minions;

        cw = g_runner.condorcet_.winner_;
        if (cw >= 0 && cw == winner_) {
            ++ncondorcet_upsets_;
        }
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  W>A, A>B pairwise. AWB voters shift to ABW to create cycle.");
            println("  Note: no completion rule.");
        }
    }
}
