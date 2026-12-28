/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
benham electoral method.
*/

import slids.string;
import slids.vector;
import benham;
import method;
import runner;
import settings;
alias slids;

/*
eliminate the candidate with the fewest first place votes
until there's a condorcet winner.
*/
ElectoralMethod : BenhamMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;

        /* wins for each candidate. */
        Vector<int> wins;
        wins.reserve(ncandidates);
        wins.resize(ncandidates);

        /* track eliminated candidates. */
        eliminated = 0;

        /* continue until there's a condorcet winner. */
        for (target_wins : (ncandidates-1)..>0) {
            /* clear the win counts. */
            for (p^ : wins) {
                p^ = 0;
            }

            /* count pairwise victories. */
            for (a : 0..(ncandidates-1)) {
                bit = 1 << a;
                if (eliminated & bit) {
                    continue;
                }
                for (b : (a + 1)..ncandidates) {
                    bit = 1 << b;
                    if (eliminated & bit) {
                        continue;
                    }
                    awins = g_runner.pairwise_.is_winner(a, b);
                    if (awins) {
                        ++wins[a];
                    } else {
                        ++wins[b];
                    }
                }
            }

            /* find the condorcet winner. */
            winner_ = -1;
            for (c : 0..ncandidates) {
                if (wins[c] == target_wins) {
                    winner_ = c;
                    break outer_loop;
                }
            }

            /*
            count first place votes.
            we will re-use wins.
            */
            for (p^ : wins) {
                p^ = 0;
            }
            eligible = ~eliminated;
            for (it : bloc_map^) {
                for (i : 0..ncandidates) {
                    which = it^.rankings_[i];
                    bit = 1 << which;
                    if (eligible & bit) {
                        wins[which] += it^.bloc_.size_;
                        break;
                    }
                }
            }

            /* find the candidate with the fewest first place votes. */
            loser = -1;
            min int = 0x7FFFFFFF;
            for (c : 0..ncandidates) {
                bit = 1 << c;
                if (eliminated & bit) {
                    continue;
                }
                count = wins[c];
                if (min >= count) {
                    loser = c;
                    min = count;
                }
            }

            /* remove the loser. */
            bit = 1 << loser;
            eliminated |= bit;

        } :outer_loop;

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;
    }

    /*
    analyze strategic voting.

    start with 3 candidates ABW.
    if W has a majority* of the first place votes then W wins.
    if W is the condorcet winner then A must manufacture a cycle.
    if B>A then W wins.
    if there are not enough AWB voters to become ABW (or BAW) then W wins.
    in addition, A,B must have more first place votes than W.
    if W has more than 1/3 of the first place votes W wins.
    W must have fewer first place votes than A,B.
    ABW voters switch to BAW.

    for each viable 3 way race, add a 4th candidate D.
    D has at least one loss.
    D has the fewest first place votes.

    for each viable 4 way race, add a 5th candidate E.
    E has at least one loss.
    E has the fewest first place votes.

    pick a round where A becomes the condorcet winner.
    count pairwise votes.
    for prior rounds:
    pick an elimination order.
    every eligible candidate must lose to some other candidate.
    try all combinations.
    prune impossible combinations.
    can't have A>B and B>A.
    if A>B by honest voters then the minion pool must be large enough to flip to B>A.
    */
    virtual void strategic_voting() {

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        nvoters = g_settings.nvoters_;

        /*
        quick feasibility test.
        if W has > 1/3 of the votes the election cannot be stolen.
        */
        wvotes = 0;
        for (it : bloc_map^) {
            which = it^.rankings_[0];
            if (which == winner_) {
                wvotes += it^.bloc_.size_;
            }
        }
        if (3*wvotes > nvoters) {
            return;
        }

        LP lp;
        Vector<int> who_beats_whom;
        who_beats_whom.resize(ncandidates);

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        villain = -1;
        min_minions = -1;
        hero = -1;
        min_angels = -1;

        println(" Benham strategic voting:");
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

            aname = candidates^[a].name_;
            s = String + "  " + aname + " is potential ";
            if (a_beats_w) {
                s += "hero.";
            } else {
                s += "villain.";
            }
            println(s);

            /*
            ==tsc==
            we need enough minions to give W a loss.
            if we can't do that then we're done.

            */

            for (round_a_wins : 0..(ncandidates-1)) {
                println(String + "   wins in round: " + round_a_wins);

                for (round : 0..round_a_wins) {
                    println(String + "    round: " + round);

                    /* initialize who beats whom. */
                    for (who : 0..ncandidates) {
                        for (whom : 0..ncandidates) {
                            /* A cannot lose to A. */
                            if (whom == who) {
                                continue;
                            }
                            /* A cannot lose to B if A beats B. */
                            if (whom < who) {
                                if (who_beats_whom[whom] == who) {
                                    continue;
                                }
                            }
                            who_beats_whom[who] = whom;
                            break;
                        }
                    }

                    while() {
                        s = String + "     " + who_beats_whom.to_string();
                        println(s);

                        /* advance who beats whom. */
                        done = false;
                        who = ncandidates - 1;
                        whom = who_beats_whom[who];
                        ++whom;
                        if (who == whom) {
                            ++whom;
                        }
                        if (whom < who) {
                            if (who_beats_whom[whom] == who) {
                                ++whom;
                            }
                        }
                        if (whom >= ncandidates) {
                            done = true;
                        }
                        if (done == false) {
                            who_beats_whom[who] = whom;
                        }
                        if (done) {
                            break;
                        }
                    }
                }

                lp.reset();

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
