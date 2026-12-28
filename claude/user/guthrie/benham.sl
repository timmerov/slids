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

    start with 3 candidates ABC where A!=B, A!=C, A!=W, B!=W.
    C may be W.
    the W>A votes are fixed.
    the A>W blocs may vote strategically.
    we want A to win this contest.
    two possibilities:
    - A is the condorcet winner.
    - ABC cycle and C is eliminated.
    note: ACB where C!=W is tested a different 3 candidate set.
    AWB where C=W can't happen because either
    - A is the hero and A>B pairwise - no cycle, or
    - A is the villain and W>A pairwise - no cycle.

    for each viable 3 way race, add a 4th candidate D.
    D has at least one loss - pick ABC.
    D has the fewest first place votes.

    for each viable 4 way race, add a 5th candidate E.
    E has at least one loss - pick ABCD.
    E has the fewest first place votes.
    */
    virtual void strategic_voting() {

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        nvoters = g_settings.nvoters_;

        /*
        quick feasibility test.
        if W has > 1/3 of the votes the election cannot be stolen by a villain.
        */
        safe_from_villain = false;
        wvotes = 0;
        for (it : bloc_map^) {
            which = it^.rankings_[0];
            if (which == winner_) {
                wvotes += it^.bloc_.size_;
            }
        }
        if (3*wvotes > nvoters) {
            safe_from_villain = true;
        }

        LP lp;
        Vector<BlocMapIter> aw_blocs;
        Vector<BlocMapIter> wa_blocs;
        Vector<int> first_place_votes;
        first_place_votes.resize(ncandidates);
        Vector<int> pairwise_votes;
        sz = ncandidates * ncandidates;
        pairwise_votes.resize(sz);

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
            /* A cannot be the winner. */
            if (a == winner_) {
                continue;
            }

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            a_beats_w = g_runner.pairwise_.is_winner(a, winner_);

            /* apply the quick feasibility check. */
            if (a_beats_w == false) {
                if (safe_from_villain) {
                    continue;
                }
            }

            aname = candidates^[a].name_;
            s = String + "  " + aname + " is a potential ";
            if (a_beats_w) {
                s += "hero.";
            } else {
                s += "villain.";
            }
            println(s);

            /* separate A>W and W>A blocs. */
            aw_blocs.clear();
            wa_blocs.clear();
            pool = 0;
            for (it : bloc_map^) {
                for (which : it^.rankings_) {
                    if (which == a) {
                        aw_blocs.append(it);
                        pool += it^.bloc_.size_;
                        break;
                    }
                    if (which == winner_) {
                        wa_blocs.append(it);
                        break;
                    }
                }
            }

            for (b : 0..ncandidates) {
                /* B cannot be A or the winner. */
                if (b == a || b == winner_) {
                    continue;
                }

                for (c : 0..ncandidates) {
                    /* C cannot be A or B. C can be the winner. */
                    if (c == a || c == b) {
                        continue;
                    }

                    /*
                    we need to make A win.
                    the W>A votes are fixed.
                    A>W votes can be changed.
                    A wins if A>B and A>C.
                    A wins if A>B>C>A pairwise and C has fewest first place votes.
                    */
                    viable = false;

                    /* clear vote counts. */
                    for (p^ : pairwise_votes) {
                        p^ = 0;
                    }
                    for (p^ : first_place_votes) {
                        p^ = 0;
                    }

                    /* add fixed first place votes. */
                    for (it : wa_blocs) {
                        for (i : 0..ncandidates) {
                            which = it^.rankings_[i];
                            if (which == a || which == b || which == c) {
                                first_place_votes[which] += it^.bloc_.size_;
                                break;
                            }
                        }
                    }

                    /* add fixed pairwise votes. */
                    for (it : wa_blocs) {
                        for (i : 0..(ncandidates-1)) {
                            ci = it^.rankings_[i];
                            for (k : (i+1)..ncandidates) {
                                ck = it^.rankings_[k];
                                idx = ci * ncandidates + ck;
                                pairwise_votes[idx] += it^.bloc_.size_;
                            }
                        }
                    }

                    /*
                    convert pairwise vote counts to margins and deficits.
                    >=0 is how many votes you can lose and still win.
                    <0 is how many votes you need to gain in order to win.
                    */
                    for (i : 0..(ncandidates-1)) {
                        for (k : (i+1)..ncandidates) {
                            if (i == k) {
                                continue;
                            }

                            ikx = i * ncandidates + k;
                            kix = k * ncandidates + i;
                            diff = pairwise_votes[ikx] - pairwise_votes[kix];
                            pairwise_votes[ikx] = diff;
                            pairwise_votes[kix] = - diff - 1;
                        }
                    }

                    abx = a * ncandidates + b;
                    acx = a * ncandidates + c;
                    bcx = b * ncandidates + c;
                    ab_margin = pairwise_votes[abx];
                    ac_margin = pairwise_votes[acx];
                    bc_margin = pairwise_votes[bcx];
                    a_firsts = first_place_votes[a];
                    b_firsts = first_place_votes[b];
                    c_firsts = first_place_votes[c];

                    /*
                    check if A can be condorcet winner.
                    make all minions vote ABC (or BAC).
                    */
                    if (ab_margin + pool >= 0 && ac_margin + pool >= 0) {
                        viable = true;
                    }

                    /*
                    check for ABC cycle that eliminates C.
                    the pool must be able to cover the:
                    - pairwise deficits and
                    - first place deficits.
                    */
                    /* loose test. */
                    if (ab_margin + pool >= 0 && bc_margin + pool >= 0) {
                        a_needs = 0;
                        if (a_firsts <= c_firsts) {
                            a_needs = c_firsts - a_firsts;
                            if (a > c) {
                                ++a_needs;
                            }
                        }
                        b_needs = 0;
                        if (b_firsts <= c_firsts) {
                            b_needs = c_firsts - b_firsts;
                            if (b > c) {
                                ++b_needs;
                            }
                        }
                        if (a_needs + b_needs <= pool) {
                            /* tight test. */
                            if (ab_margin + pool - 2 * b_needs >= 0) {
                                viable = true;
                            }
                        }
                    }

                    if (viable == false) {
                        continue;
                    }
                    bname = candidates^[b].name_;
                    cname = candidates^[c].name_;
                    s = String + "   " + aname + bname + cname;
                    println(s);
                }
            }

            /*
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
            */ lp; a_beats_w;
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
