/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
benham electoral method.
*/

import slids.dump;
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
        Vector<int> participants;
        participants.reserve(ncandidates);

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
                    viable_cw = false;
                    if (ab_margin + pool >= 0 && ac_margin + pool >= 0) {
                        viable_cw = true;
                    }

                    /*
                    check for ABC cycle that eliminates C.
                    the pool must be able to cover the:
                    - pairwise deficits and
                    - first place deficits.
                    */
                    viable_cycle = false;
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
                                viable_cycle = true;
                            }
                        }
                    }

                    if (viable_cw == false && viable_cycle == false) {
                        continue;
                    }

                    participants.clear();
                    participants.append(a);
                    participants.append(b);
                    participants.append(c);
                    println(String + "   " + participants.to_string()
                        + " cw:" + viable_cw + " cycle:" + viable_cycle);

                    more = true;
                    while (more) {
                        println(String + "    " + participants.to_string());

                        /*
                        check these participants.
                        if not viable then done.
                        add a candidate D.
                        D cannot be the condorcet winner.
                        D must lose to some other candidate X.
                        D must have the smallest number of first place votes.
                        repeat for all X.
                        add another candidate - repeat.
                        repeat for all D.
                        */

                        more = false;
                    }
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

/*
seems like we want to do strategic voting top down.
W is honest winner.
A is hero/villain.
the W>A votes are fixed.
the A>W voters are minions.
can A+minions beat B? no, next B.
add candidate C.
can A be the condorcet winner? yes, done.
can we give C the fewest first place votes? no, done.
this distributes some of the pool to A or B first.
they are effectively added to the fixed votes.
can we give every candidate a loss?
two possible cycles: ABC ACB.
if no, then B or C is condorcet winner. done.


minions are AW >= ABW + AWB + BAW.
ABW = ABWC + ABCW + ACBW + CABW
ABCW = ABCWD + ABCDW + ABDCW + ADBCW + DABCW
for A>B we need WAB + ABW + AWB > WBA + BAW
for A>C we need WAC + ACW + AWC > WCA + CAW

elimination order: - round 0:
make A the condorcet winner.
elimination order: B round 0:
B must have the fewest first place votes.
this ties up a bunch of minion votes.
every candidate must have at least one loss.
try all possibilities?
round 1:
make A the condorcet winner.
try all B's.
elimination order: BC round 0:
C must have the fewest first place votes.
every candidate must have at least one loss.
*/

/*
this isn't quite right:

elimination order: XX_XX_XX A.
A must beat B,C,D,E else next order.
elimination order: Bb_XX_XX A.
B must have the fewest first place votes else next order.
A must beat C,D,E else next order.
B must lose to a b in ACDE else next b, order.
elimination order: Bb_Cc_XX A.
B must have the fewest first place votes else next order.
eliminate B.
C must have the fewest first place votes else next order.
eliminate C.
A must beat D,E else next order.
B must lose to a b in ACDE else next b, order.
C must lose to a c in ADE else next c then next b, order.
elimination order: Bb_Cc_Dd A.
B must have the fewest first place votes else next order.
eliminate B.
C must have the fewest first place votes else next order.
eliminate C.
D must have the fewest first place votes else next order.
eliminate D.
A must beat E else next order.
B must lose to a b in ACDE else next b, order.
C must lose to a c in ADE else next c, b, order.
D must lose to a d in AE else next d, c, b, order.

reasons:
A must be the first candidate to be the CW.
must ensure every candidate has a loss in prior rounds.
every eligible candidate except A must have a bully.

improvement:
we know which matchups can't be changed.
like A might always lose to B.
skip those tests.

improvement:
if the CW test fails keep diving.
if the other tests fail then they will always fail.
prune this tree.

improvement:
B loses to b every round until b is eliminated.
then B needs to find a new bully.
*/

/*
order A:
A must beat BCDE.
check for auto-wins and auto-losses.

order B_A, bullies: xabcd
B must have fewest first place votes.
BCDE must have bullies.
if infeasible then advance B backtrack, do not dive.
eliminate B.
A must beat CDE. solve and save.
dive.
permute bullies. repeat.
we must check all bullies.
excepting auto-losses.

order BC_A, bullies: xabcd, xaacd
preserve bullies until the bully is eliminated.
only need to check when the bully changes.
eliminating a candidate doesn't change the relative rankings of any surviving pair.
B must have fewest first place votes in round 0.
BCDE must have bullies.
eliminiate B.
C must have fewest first place votes in round 1.
CDE must have bullies.
if infeasible then advance C backtrack, do not dive.
eliminate C.
A must beat DE. solve and save.
dive.
permute bullies. repeat.

order BCD_A, bullies: xabcd, xaacd, xaaad
B must have fewest first place votes in round 0.
BCDE must have bullies.
eliminiate B.
C must have fewest first place votes in round 1.
CDE must have bullies.
eliminiate C.
D must have fewest first place votes in round 2.
DE must have bullies.
if infeasible then advance D backtrack, do not dive.
eliminate D.
A must beat E. solve and save.

seems like we need almost N! strategic minions.
it's always safe to never rank B first.
B is the first candidate to be eliminated.
*/
