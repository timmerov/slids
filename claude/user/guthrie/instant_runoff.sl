/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
instant runoff electoral method.
*/

import slids.dump;
import slids.string;
import slids.vector;
import instant_runoff;
import method;
import runner;
import settings;
alias slids;

/*
instant runoff voting.
*/
ElectoralMethod : InstantRunoffMethod() {
    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        int nvoters = g_settings.nvoters_;

        winner_ = -1;

        /* copy the voter blocs. */
        nblocs int = bloc_map^.size();
        RankedChoices ranked_choices;
        ranked_choices.reserve(nblocs);
        for (it : bloc_map^) {
            ranked_choice = ranked_choices.append();
            ranked_choice^.rankings_ = it^.rankings_;
            ranked_choice^.size_ = it^.bloc_.size_;
        }

        /* allocate vote counts. */
        Vector<int> counts;
        counts.reserve(ncandidates);
        counts.resize(ncandidates);

        /* initialize a list of elligible candidates. */
        Vector<int> elligible;
        elligible.reserve(ncandidates);
        elligible.resize(ncandidates);
        for (i : 0..ncandidates) {
            elligible[i] = i;
        }

        /* repeat until we have a winner. */
        for (nc : ncandidates..>0) {
            /* clear the vote counts. */
            for (i : 0..ncandidates) {
                counts[i] = 0;
            }

            /* count the first place votes. */
            for (rc : ranked_choices) {
                int which = rc^.rankings_[0];
                counts[which] += rc^.size_;
            }

            /* find the candidates with the most and least first place votes. */
            int winner = -1;
            int loser = -1;
            int max = -1;
            int min = 0x7FFFFFFF;
            for (i : 0..nc) {
                int which = elligible[i];
                int count = counts[which];
                /* by rule, first in the list wins ties. */
                if (max < count) {
                    winner = which;
                    max = count;
                }
                /* by rule, last in the list loses ties. */
                if (min >= count) {
                    loser = which;
                    min = count;
                }
            }

            /* check for a majority winner. */
            if (2*max > nvoters) {
                winner_ = winner;
                break;
            }

            /* remove the loser from the rankings. */
            for (rc : ranked_choices) {
                for (i : 0..nc) {
                    int which = rc^.rankings_[i];
                    if (which == loser) {
                        rc^.rankings_.remove(i);
                        break;
                    }
                }
            }

            /* remove the loser from the candidate list. */
            for (i : 0..nc) {
                int which = elligible[i];
                if (which == loser) {
                    elligible.remove(i);
                    break;
                }
            }
        }

        if (winner_ < 0) {
            println("=tsc= uh oh! irv failed to find winner." );
        }

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;
    }

    virtual void strategic_voting() {
        /*
        W is the honest winner.
        A is the villain if a majority prefer W>A.
        A is the hero if a majority prefer A>W.
        the objective is to shift A>W votes so
        A gets a majority before being eliminated.
        */

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        nvoters = g_settings.nvoters_;

        /*
        quick feasibility test.
        if W has > 1/3 of the votes the election cannot be stolen.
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
        votes_size = ncandidates * ncandidates;
        Vector<LP:Expr> votes;
        votes.reserve(votes_size);
        Vector<LP:Expr> strategic_minions;
        strategic_minions.reserve(votes_size);
        Rankings elimination_order;
        elimination_order.reserve(ncandidates);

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
            //dump(#a);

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

            /*
            the strategy:

            A is the villain. B is the honest winner. 5 candidates.
            pick an elimination order: BCDE
            need variables for blocs of honest minions.
            minion pool = honest minions + S.
            need 4 strategic minions who vote ABCD in the first round.
            A+B+C+D = S
            must have votes[E] < votes[X] for X=ABCD.
            then we need 3 strategic minions for the second round: A'B'C'.
            X'>=X for X=ABC
            A'+B'+C' = S
            votes[D] < votes[X] for X=ABC
            then we need 2 strategic minions for the third round: A''B''.
            X''>=X' for X=AB
            A''+B'' = S
            votes[C] < votes[X] for X=AB
            for the fourth and final round, all of the strategic minions are
            voting for A.
            votes[B] < votes[A]

            we could handle majorities separately.
            if X gets an early majority then they win.
            we don't need to add the complication of A wins with majority in
            an early round.
            */

            /* establish an elimination order. */
            elimination_order.clear();
            for (c : 0..ncandidates) {
                if (c == a) {
                    continue;
                }
                elimination_order.append(c);
            }
            elimination_order.append(a);

            for (iter = 0) () {iter++;} {
                /* begin linear programming. */
                lp.reset();

                /* vote counts for every candidate in every round. */
                votes.clear();
                votes.resize(votes_size);

                /* merge honest minions ranking blocs into schedule blocks. */
                ScheduleMap honest_minions;

                /* do a bunch of things at once. */
                LP:Expr pool;
                for (it : bloc_map^) {
                    schedule = rankings_to_schedule(it^.rankings_, elimination_order);
                    for (which : it^.rankings_) {
                        if (which == winner_) {
                            /* non-minions always vote honestly. */
                            for (round : 0..ncandidates) {
                                c = schedule[round];
                                idx = round * ncandidates + c;
                                votes[idx] += it^.bloc_.size_;
                            }
                            break;
                        }
                        if (which == a) {
                            /* merge honest minion blocs. */
                            found_it = honest_minions.find(schedule);
                            if (found_it == honest_minions.end()) {
                                SizeVar sv;
                                sv.size_ = it^.bloc_.size_;
                                honest_minions.insert(schedule, sv);
                            } else {
                                found_it^.sv_.size_ += it^.bloc_.size_;
                            }
                            break;
                        }
                    }
                }

                /* create the honest minions. */
                for (it : honest_minions) {
                    /* honest minions are not costly and vote honestly. */
                    name = String + "h" + it^.schedule_.to_string();
                    var = lp.add_var(name, false);
                    it^.sv_.var_ = var;
                    for (round : 0..ncandidates) {
                        which = it^.key_[round];
                        idx = round * ncandidates + which;
                        votes[idx] += var;
                    }
                    /* add the bloc to the pool. */
                    pool += it^.sv_.size_;
                    /* remove the honest minions from the pool. */
                    pool -= var;
                }

                /* create strategic minion variables. */
                strategic_minions.clear();
                strategic_minions.resize(votes_size);
                done_bits = 1 << elimination_order[0];
                LP:Expr costly_minions;
                for (round : 0..(ncandidates-1)) {
                    for (c : 0..ncandidates) {
                        bit = 1 << c;
                        if (done_bits & bit) {
                            continue;
                        }
                        /* create vars for strategic minions. some are costly. */
                        ch char = 'A' + c;
                        name = String + "s" + ch + round;
                        is_costly = (round == 0);
                        var LP:Expr = lp.add_var(name, is_costly);
                        idx = round * ncandidates + c;
                        strategic_minions[idx] = var;

                        /* add votes from strategic minions. */
                        votes[idx] += var;

                        /* remove strategic minions from the pool - once. */
                        if (is_costly) {
                            pool -= var;
                            costly_minions += var;
                        }
                    }
                    /* remove the eliminated candidate. */
                    eliminated = elimination_order[round];
                    done_bits |= 1 << eliminated;
                }

                /* constrain the number of honest minions. */
                for (it : honest_minions) {
                    var_expr LP:Expr = it^.sv_.var_;
                    row = var_expr + LP:lte + it^.sv_.size_;
                    lp.add_row(row);
                }

                /* the pool constraint. */
                row = pool + LP:eq + 0;
                lp.add_row(row);

                /* constrain the strategic minions. */
                done_bits = 1 << elimination_order[0];
                for (round : 1..(ncandidates-1)) {
                    LP:Expr sum;
                    for (c : 0..ncandidates) {
                        bit = 1 << c;
                        if (done_bits & bit) {
                            continue;
                        }
                        /* add the strategic minion to the constraint. */
                        idx = round * ncandidates + c;
                        sum += strategic_minions[idx];

                        /*
                        votes for the eliminated candidate transfer to the others.
                        their votes can never go down.
                        */
                        row = strategic_minions[idx] + LP:gte + strategic_minions[idx-ncandidates];
                        lp.add_row(row);
                    }
                    /* add the constraint. */
                    row = sum + LP:eq + costly_minions;
                    lp.add_row(row);
                    /* remove the eliminated candidate. */
                    eliminated = elimination_order[round];
                    done_bits |= 1 << eliminated;
                }

                /* compare the votes for every round. */
                done_bits = 0;
                for (round : 0..(ncandidates-1)) {
                    eliminated = elimination_order[round];
                    done_bits |= 1 << eliminated;
                    for (c : 0..ncandidates) {
                        bit = 1 << c;
                        if (done_bits & bit) {
                            continue;
                        }
                        c_idx = round * ncandidates + c;
                        e_idx = round * ncandidates + eliminated;
                        row = LP:Expr + votes[c_idx] + gt_or_gte(c,eliminated) + votes[e_idx];
                        lp.add_row(row);
                    }
                }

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

                done = permute(elimination_order, ncandidates-1);
                if (done) {
                    break;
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
            println("  A>W voters eliminate W early.");
        }
    }
}
