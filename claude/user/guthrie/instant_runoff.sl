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
        for (nc : ncandidates..>0-1) {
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

        LP lp;
        Rankings order;
        order.reserve(ncandidates);
        Rankings elimination_order;
        elimination_order.reserve(ncandidates);
        BlocMapIters wa_blocs;
        BlocMapIters aw_blocs;

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        villain = -1;
        villainb = -1;
        min_minions = -1;
        hero = -1;
        herob = -1;
        min_angels = -1;

        /* generate permutation orders. */
        alias Orders = Vector<Rankings>;
        Orders orders;
        order.clear();
        for (c : 0..ncandidates) {
            order.append(c);
        }
        while() {
            orders.append(order);
            done = permute(order);
            if (done) {
                break;
            }
        }

        for (a : 0..ncandidates) {
            if (a == winner_) {
                continue;
            }
            dump(#a);

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            a_beats_w = g_runner.pairwise_.is_winner(a, winner_);

            /* separate blocs that prefer: W>A and A>W. */
            wa_blocs.clear();
            aw_blocs.clear();
            for (it : bloc_map^) {
                for (which : it^.rankings_) {
                    if (which == winner_) {
                        wa_blocs.append(it);
                        break;
                    }
                    if (which == a) {
                        aw_blocs.append(it);
                        break;
                    }
                }
            }

            /* find a B who loses to A in the final round. */
            for (b : 0..ncandidates) {
                if (b == a) {
                    continue;
                }
                /* villains (W>A) can never win when B is W. */
                if (a_beats_w == false && b == winner_) {
                    continue;
                }
                dump(#b);

                /* establish an elimination order. */
                elimination_order.clear();
                for (c : 0..ncandidates) {
                    if (c == a || c == b) {
                        continue;
                    }
                    elimination_order.append(c);
                }
                elimination_order.append(b);
                elimination_order.append(a);

                for (iter = 0) () {iter++;} {
                    dump(#iter);
                    //lp.verbose_ = (a == 2 && b == 3 && iter==0);

                    /* convert the bloc map to a schedule map. */
                    void bloc_map_to_schedule(
                        BlocMapIters^ bloc_map,
                        ScheduleMap^ schedule_map
                    ) {
                        for (it : bloc_map^) {
                            schedule = rankings_to_schedule(it^.rankings_, elimination_order);
                            found_it = schedule_map^.find(schedule);
                            if (found_it == schedule_map^.end()) {
                                SizeVar sv;
                                sv.size_ = it^.bloc_.size_;
                                schedule_map^.insert(schedule, sv);
                            } else {
                                found_it^.sv_.size_ += it^.bloc_.size_;
                            }
                        }
                    }
                    /*
                    wa_schedules holds this size of the bloc. no variable.
                    aw_schedules holds the size of the bloc
                    and the variable which is number of minions who vote honestly.
                    */
                    ScheduleMap wa_schedules;
                    ScheduleMap aw_schedules;
                    bloc_map_to_schedule(wa_blocs, wa_schedules);
                    bloc_map_to_schedule(aw_blocs, aw_schedules);

                    /*
                    convert orders to schedule map.
                    schedules holds the variable which is the number
                    of minions who vote strategically.
                    */
                    void orders_to_schedule(
                        Orders^ orders,
                        ScheduleMap^ schedule_map
                    ) {
                        for (it : orders^) {
                            schedule = rankings_to_schedule(it, elimination_order);
                            found_it = schedule_map^.find(schedule);
                            if (found_it == schedule_map^.end()) {
                                schedule_map^.insert(schedule, SizeVar);
                            }
                        }
                    }
                    ScheduleMap schedules;
                    orders_to_schedule(orders, schedules);

                    /* begin linear programming. */
                    lp.reset();

                    /*
                    add variables.
                    we want to minimize the number of strategic minions.
                    honest minions are free ie no cost ie is_costly=false.
                    */
                    for (it : aw_schedules) {
                        name = String + "h" + it^.schedule_.to_string();
                        /* honest minion. */
                        it^.sv_.var_ = lp.add_var(name, false);
                    }
                    for (it : schedules) {
                        name = String + "s" + it^.schedule_.to_string();
                        /* strategic minion. */
                        it^.sv_.var_ = lp.add_var(name, true);
                    }

                    /*
                    constraint: aw are limited by the bloc size.
                    constraint: total minions defecting from all honest blocks
                    equals total minions landing on all strategic blocks.
                    since that's an equality, we need to add it twice with >= and <=.
                    */
                    pool = 0;
                    LP:Expr expr;
                    for (it : aw_schedules) {
                        /* constraint: honest minions <= bloc size. */
                        row = LP:Expr + it^.sv_.var_ + LP:lte + it^.sv_.size_;
                        lp.add_row(row);
                        pool += it^.sv_.size_;
                        expr += it^.sv_.var_;
                    }
                    for (it : schedules) {
                        expr += it^.sv_.var_;
                    }

                    /*
                    constraint: honest minions + strategic minions = pool size.
                    since this is an equality, it must be added twice.
                    */
                    row = expr + LP:lte + pool;
                    lp.add_row(row);
                    row = expr + LP:gte + pool;
                    lp.add_row(row);

                    /* for each round */
                    elligible = (1<<ncandidates) - 1;
                    for (round : 0..(ncandidates-1)) {
                        /* vote totals */
                        Vector<LP:Expr> votes;
                        votes.resize(ncandidates);
                        for (it : wa_schedules) {
                            which = it^.schedule_[round];
                            votes[which] += it^.sv_.size_;
                        }
                        for (it : aw_schedules) {
                            which = it^.schedule_[round];
                            votes[which] += LP:Expr + it^.sv_.var_;
                        }
                        for (it : schedules) {
                            which = it^.schedule_[round];
                            /* minions land in this strategic bloc. */
                            votes[which] += it^.sv_.var_;
                        }

                        /* remove the eliminated candidate. */
                        eliminated = elimination_order[round];
                        bit = 1 << eliminated;
                        elligible &= ~bit;

                        /* add the vote total equations. */
                        for (i : 0..ncandidates) {
                            bit = 1<<i;
                            if (bit & elligible) {
                                expr = votes[i] + gt_or_gte(i,eliminated) + votes[eliminated];
                                lp.add_row(expr);
                            }
                        }
                    }

                    /* find a solution. */
                    lp.check();
                    lp.solve();
                    if (a_beats_w) {
                        lp.solve_integral(min_angels);
                    } else {
                        lp.solve_integral(min_minions);
                    }

                    /* every solution is better. save it. */
                    if (lp.solved_integral_) {
                        if (a_beats_w) {
                            hero = a;
                            herob = b;
                            min_angels = lp.get_minimum();
                        } else {
                            villain = a;
                            villainb = b;
                            min_minions = lp.get_minimum();
                        }
                    }

                    done = permute(elimination_order, ncandidates-2);
                    if (done) {
                        break;
                    }
                }
            }
        }
        dump(#villain);

        /* save stats for villains. */
        if (villain >= 0) {
            namev = candidates^[villain].name_;
            nameb = candidates^[villainb].name_;
            println(String + " " + name_ + " (worse): " + namev + " needs " + min_minions
                + " voters to create a " + namev + " vs " + nameb + " final.");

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
            nameb = candidates^[herob].name_;
            println(String + " " + name_ + " (better): " + nameh + " needs " + min_angels
                + " voters to create a " + nameh + " vs " + nameb + " final.");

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
