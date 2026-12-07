/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
coombs electoral method.
*/

import slids.string;
import slids.vector;
import coombs;
import method;
import runner;
import settings;
alias slids;

/*
find the coombs winner.
*/
ElectoralMethod : CoombsMethod() {

    _() { }
    virtual ~() { }

    virtual void find_winner(
        bool quiet
    ) {
        int ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        nvoters = g_settings.nvoters_;

        winner_ = -1;
        majority = nvoters/2 + 1;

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
        for (nc : ncandidates..>1-1) {
            /* clear the vote counts. */
            for (i : 0..ncandidates) {
                counts[i] = 0;
            }

            /* count the first place votes. */
            for (rc : ranked_choices) {
                int which = rc^.rankings_[0];
                counts[which] += rc^.size_;
            }

            /* check for a strict majority. */
            for (which : elligible) {
                int count = counts[which];
                if (count >= majority) {
                    elligible[0] = which;
                    break winner_loop;
                }
            }

            /* clear the vote counts. */
            for (i : 0..ncandidates) {
                counts[i] = 0;
            }

            /* count the last place votes. */
            int ix = nc - 1;
            for (rc : ranked_choices) {
                int which = rc^.rankings_[ix];
                counts[which] += rc^.size_;
            }

            /* find the candidates with the most last place votes. */
            int loser = -1;
            int max = -1;
            for (i : 0..nc) {
                int which = elligible[i];
                int count = counts[which];
                /* by rule, last in the list loses ties. */
                if (max <= count) {
                    loser = which;
                    max = count;
                }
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
        } :winner_loop;

        /* winner has a majority or is the last elligible candidate. */
        winner_ = elligible[0];

        /* accumulate the utility. */
        candidate = ^candidates^[winner_];
        total_utility_ += candidate^.utility_;
    }

    virtual void strategic_voting() {
        /*
        W is the honest winner.
        A is the villain if a majority prefer W>A.
        A is the hero if a majority prefer A>W.
        the objective is to shift A>W votes so A is not eliminated.
        */

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        bloc_map = ^g_runner.bloc_map_;
        nvoters = g_settings.nvoters_;

        LP lp;
        Rankings elimination_pool;
        Rankings elimination_order;
        elimination_pool.reserve(ncandidates);
        elimination_order.reserve(ncandidates);
        Vector<LP:Expr> votes;
        votes.reserve(ncandidates);
        BlocMapIters wa_blocs;
        BlocMapIters aw_blocs;

        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        villain = -1;
        min_minions = -1;
        hero = -1;
        min_angels = -1;
        majority = nvoters/2 + 1;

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

            /* find blocs that prefer: W>A and A>W. */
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

            /*
            establish an elimination order.
            this is a bit complex.
            put all of the not-a candidates into a pool.
            a bitfield determines which candidates are "in" this stage.
            we cycle through all possible permutations of the currently "in" candidates.
            then increment the bitfield.
            which runs from 0 to 2^N.
            */
            elimination_pool.clear();
            for (c : 0..ncandidates) {
                if (c == a) {
                    continue;
                }
                elimination_pool.append(c);
            }
            elimination_pool_size = ncandidates - 1;
            elimination_limit = 1 << elimination_pool_size;

            elimination_bitfield = 0;
            elimination_order.clear();
            while() {
                /* convert the bloc map to a schedule map. */
                void bloc_map_to_schedule(
                    BlocMapIters^ bloc_map,
                    ScheduleMap^ schedule_map
                ) {
                    for (it : bloc_map^) {
                        forward = rankings_to_schedule(it^.rankings_, elimination_order);
                        backward = rankings_to_last_first_schedule(it^.rankings_, elimination_order);
                        Rankings key;
                        key.reserve(forward.size() + backward.size());
                        for (r : forward) {
                            key.append(r);
                        }
                        for (r : backward) {
                            key.append(r);
                        }
                        found_it = schedule_map^.find(key);
                        if (found_it == schedule_map^.end()) {
                            SizeVar sv;
                            sv.size_ = it^.bloc_.size_;
                            schedule_map^.insert(key, sv);
                        } else {
                            found_it^.sv_.size_ += it^.bloc_.size_;
                        }
                    }
                }
                /*
                wa_schedules holds this size of the bloc. no variable.
                aw_schedules holds both the size of the bloc
                and the variable which is number of minions who vote honestly.
                */
                ScheduleMap wa_schedules;
                ScheduleMap aw_schedules;
                bloc_map_to_schedule(wa_blocs, wa_schedules);
                bloc_map_to_schedule(aw_blocs, aw_schedules);

                /* begin linear programming. */
                lp.reset();

                /*
                add variables.
                we want to minimize the number of strategic minions.
                honest minions are free ie no cost ie is_costly=false.
                */
                for (it : aw_schedules) {
                    name = String + "h" + it^.schedule_.to_string();
                    /* honest minions. */
                    it^.sv_.var_ = lp.add_var(name, false);
                }
                /* strategic minions. */
                name = String + "s" + elimination_order.to_string();
                ab_var = lp.add_var(name + "AB", true);

                /*
                constraint: aw is limited by the bloc size.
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
                expr += ab_var;

                /*
                constraint: honest minions + strategic minions = pool size.
                since this is an equality, it must be added twice.
                */
                row = expr + LP:lte + pool;
                lp.add_row(row);
                row = expr + LP:gte + pool;
                lp.add_row(row);

                /* how many rounds until A must have a majority? */
                nrounds int = elimination_order.size();

                /*
                n+1 rounds.
                A must have a strict majority in the last round.
                no other eligible candidate may have a majority in any other round.
                */
                eligible = (1<<ncandidates) - 1;
                for (round : 0..<=nrounds) {
                    /* last round. */
                    if (round == nrounds) {
                        /* count A votes. */
                        LP:Expr expr;
                        for (it : wa_schedules) {
                            which = it^.schedule_[round];
                            if (which == a) {
                                expr += it^.sv_.size_;
                            }
                        }
                        for (it : aw_schedules) {
                            which = it^.schedule_[round];
                            if (which == a) {
                                expr += LP:Expr + it^.sv_.var_;
                            }
                        }
                        /* A must have strict majority. */
                        row = expr + ab_var + LP:gte + majority;
                        lp.add_row(row);
                    } else {
                        /* count all other votes. */
                        votes.clear();
                        votes.resize(ncandidates);
                        for (it : wa_schedules) {
                            which = it^.schedule_[round];
                            if (which != a) {
                                votes[which] += it^.sv_.size_;
                            }
                        }
                        for (it : aw_schedules) {
                            which = it^.schedule_[round];
                            if (which != a) {
                                votes[which] += LP:Expr + it^.sv_.var_;
                            }
                        }

                        /* no eligible candidate may have a majority. */
                        for (c : 0..ncandidates) {
                            if (c == a) {
                                continue;
                            }
                            bit = 1 << c;
                            if (eligible & bit) {
                                row = votes[c] + LP:lt + majority;
                                lp.add_row(row);
                            }
                        }
                    }

                    /* the first round does not eliminate a candidate. */
                    if (round > 0) {
                        /* the vote against schedule is after the vote for schedule. */
                        eround = round - 1;
                        idx = eround + ncandidates;

                        /* count all against votes. */
                        eliminated = elimination_order[eround];
                        votes.clear();
                        votes.resize(ncandidates);
                        for (it : wa_schedules) {
                            which = it^.schedule_[idx];
                            votes[which] += it^.sv_.size_;
                        }
                        for (it : aw_schedules) {
                            which = it^.schedule_[idx];
                            votes[which] += LP:Expr + it^.sv_.var_;
                        }
                        votes[eliminated] += ab_var;

                        /* remove the eliminated candidate. */
                        bit = 1 << eliminated;
                        eligible &= ~bit;

                        /*
                        the eliminated candidate must have more votes against
                        than any other elligible candidate.
                        */
                        for (c : 0..ncandidates) {
                            bit = 1 << c;
                            if (eligible & bit) {
                                row = votes[c] + lt_or_lte(c, eliminated) + votes[eliminated];
                                lp.add_row(row);
                            }
                        }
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
                if (lp.solved_integral_) {
                    if (a_beats_w) {
                        hero = a;
                        min_angels = lp.get_minimum();
                    } else {
                        villain = a;
                        min_minions = lp.get_minimum();
                    }
                }

                /* cycle through all possible permutations. */
                done = permute(elimination_order);
                if (done == false) {
                    continue;
                }

                /* update the "in" candidates. */
                ++elimination_bitfield;
                if (elimination_bitfield >= elimination_limit) {
                    break;
                }

                /* copy the new "in" candidates to the order. */
                elimination_order.clear();
                for (i : 0..elimination_pool_size) {
                    bit = 1 << i;
                    if (elimination_bitfield & bit) {
                        which = elimination_pool[i];
                        elimination_order.append(which);
                    }
                }
            }
        }

        /* save stats for villains. */
        if (villain >= 0) {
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

        /* save stats for heroes. */
        if (hero >= 0) {
            nameh = candidates^[hero].name_;
            println(String + " " + name_ + " (better): " + nameh + " needs " + min_angels
                + " voters to vote strategically.");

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
