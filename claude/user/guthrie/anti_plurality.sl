/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
anti-plurality electoral method.
*/

import slids.string;
import slids.vector;
import anti_plurality;
import method;
import runner;
import settings;
alias slids;

/*
find the anti-plurality winner.
*/
ElectoralMethod : AntiPluralityMethod() {

    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        Vector<int> counts;
        counts.reserve(ncandidates);
        counts.resize(ncandidates);

        /* clear the counts. */
        for (i : 0..ncandidates) {
            counts[i] = 0;
        }

        /* sum the votes. */
        int pos = ncandidates - 1;
        for (it : bloc_map^) {
            int last = it^.rankings_[pos];
            counts[last] += it^.bloc_.size_;
        }

        /* find the winner. */
        winner_ = 0;
        int votes = 0x7FFFFFFF;
        for (i : 0..ncandidates) {
            int count = counts[i];
            if (count <= votes) {
                winner_ = i;
                votes = count;
            }
        }

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;
    }

    /* analyze strategic voting. */
    virtual void strategic_voting() {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        Vector<int> counts;
        Vector<int> minions;
        counts.resize(ncandidates);
        minions.resize(ncandidates);

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing candidate.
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
            we're looking for both good and bad strategic voting.
            */
            a_beats_w = g_runner.pairwise_.is_winner(a, winner_);

            /*
            the W>A voters are going to vote honestly.
            we need to know the W>A and A>W counts for each candidate.
            check the victory margin for A v X.
            if negative then we have a deficit.
            zero it as much as possible with honest minions.
            otherwise accumulate the total deficit.
            */

            /* clear vote counts. */
            for (p^ : counts) {
                p^ = 0;
            }
            for (p^ : minions) {
                p^ = 0;
            }

            /* count last place votes. */
            last = ncandidates - 1;
            for (it : bloc_map^) {
                which = it^.rankings_[last];
                size = it^.bloc_.size_;
                for (c : it^.rankings_) {
                    if (c == a) {
                        minions[which] += size;
                        break;
                    }
                    if (c == winner_) {
                        counts[which] += size;
                        break;
                    }
                }
            }

            /* determine the surplus and the deficit. */
            surplus = 0;
            deficit = 0;
            for (c : 0..ncandidates) {
                if (c == a) {
                    continue;
                }
                /*
                margin is how many votes A can gain and still lose to C.
                when it's negative we have to add votes to C.
                some or all of the C-last minions need to vote honestly.
                the rest if any join the surplus pool.
                */
                margin = loss_margin(a, c, counts[a], counts[c]);
                if (margin < 0) {
                    margin = - margin;
                    if (margin > minions[c]) {
                        margin -= minions[c];
                        minions[c] = 0;
                    } else {
                        minions[c] -= margin;
                        margin = 0;
                    }
                    deficit += margin;
                }
                surplus += minions[c];
            }

            /* ensure we have enough minions. */
            if (deficit > surplus) {
                continue;
            }

            /* save new minimums. */
            if (a_beats_w) {
                if (min_angels < 0
                ||  min_angels > deficit) {
                    min_angels = deficit;
                    hero = a;
                }
            } else {
                if (min_minions < 0
                ||  min_minions > deficit) {
                    min_minions = deficit;
                    villain = a;
                }
            }
        }

        /* save stats for villains. */
        if (villain >= 0) {
            String others;
            for (c : 0..ncandidates) {
                if (c == villain) {
                    continue;
                }
                if (others.size()) {
                    others += ",";
                }
                others += candidates^[c].name_;
            }

            namew = candidates^[winner_].name_;
            namev = candidates^[villain].name_;
            println(String + " " + name_ + " (worse): " + min_minions + " " + namev
                + ">" + namew + " voters to veto " + others + ".");

            ++nvillains_;
            nminions_ += min_minions;

            cw = g_runner.condorcet_.winner_;
            if (cw >= 0 && cw == winner_) {
                ++ncondorcet_upsets_;
            }
        }

        /* save stats for heroes. */
        if (hero >= 0) {
            String others;
            for (c : 0..ncandidates) {
                if (c == hero) {
                    continue;
                }
                if (others.size()) {
                    others += ",";
                }
                others += candidates^[c].name_;
            }

            namew = candidates^[winner_].name_;
            nameh = candidates^[hero].name_;
            println(String + " " + name_ + " (better): " + min_angels + " " + nameh
                + ">" + namew + " voters to veto " + others + ".");

            ++nheroes_;
            nangels_ += min_angels;
        }
    }

    /* pretty print strategic voting summary. */
    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  voters who prefer A>W veto all others.");
        }
    }
}
