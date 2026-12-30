/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
benham electoral method.
*/

import slids.algorithm;
import slids.dump;
import slids.string;
import+ slids.vector;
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

    /* delegate responsibility. */
    virtual void strategic_voting() {
        candidates = ^g_runner.candidates_;

        StrategicVoting sv;
        sv.run();

        /* save stats for villains. */
        if (sv.villain_ >= 0) {
            namev = candidates^[sv.villain_].name_;
            println(String + " " + name_ + " (worse): " + namev + " needs " + sv.min_minions_
                + " strategic voters.");

            ++nvillains_;
            nminions_ += sv.min_minions_;

            cw = g_runner.condorcet_.winner_;
            if (cw >= 0 && cw == winner_) {
                ++ncondorcet_upsets_;
            }
        }

        /* save stats for heroes. */
        if (sv.hero_ >= 0) {
            nameh = candidates^[sv.hero_].name_;
            println(String + " " + name_ + " (better): " + nameh + " needs " + sv.min_angels_
                + " strategic voters.");

            ++nheroes_;
            nangels_ += sv.min_angels_;
        }
    }

    virtual void print_strategic_results() {
        ElectoralMethod:print_strategic_results();
        if (g_settings.explain_strategies_) { void;
            println("  A>W voters vote strategically.");
        }
    }
}

HonestMinion(
    BlocMapIter bmit_,
    LP:Var var_
) {
}
alias HonestMinions = Vector<HonestMinion>;

StrategicMinion(
    Rankings rankings_,
    LP:Var var_
) {
}
alias StrategicMinions = Vector<StrategicMinion>;

StrategicVoting(
    /* outputs */
    int villain_ = -1,
    int min_minions_ = -1,
    int hero_ = -1,
    int min_angels_ = -1,

    /* internals */
    bool safe_from_villain_ = false,
    bool a_beats_w_ = false,
    int a_ = -1,
    int pool_,
    LP lp_,
    HonestMinions honest_minions_,
    Vector<BlocMapIter> wa_blocs_,
    Vector<int> first_place_votes_,
    Vector<int> pairwise_votes_,
    Vector<int> participants_,
    Vector<LP:Expr> constraints_,
    Vector<int> elimination_order_,
    Vector<LP:Expr> votes_,
    StrategicMinions strategic_minions_
) {
    /*
    analyze strategic voting.

    ==tsc== comment out of date.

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
    void run() {
        /*
        we're looking for the minimum number of strategic
        voters it would take to replace the honest winner
        with a min/maxxing villain or hero candidate.
        */
        villain_ = -1;
        min_minions_ = -1;
        hero_ = -1;
        min_angels_ = -1;

        init();
        set_safe_from_villain();
        try_all_challengers();
    }

    /* allocate resources. */
    void init() {
        ncandidates = g_settings.ncandidates_;
        sz = ncandidates * ncandidates;

        first_place_votes_.resize(ncandidates);
        pairwise_votes_.resize(sz);
        participants_.reserve(ncandidates);
        elimination_order_.reserve(ncandidates);
        votes_.resize(ncandidates);
        init_strategic_minions();
    }

    /*
    initialize rankings for strategic minions.
    */
    void init_strategic_minions() {
        /* reserve space. */
        ncandidates = g_settings.ncandidates_;
        sz = 1;
        for (i : 2..<=ncandidates) {
            sz *= i;
        }
        strategic_minions_.reserve(sz);

        /* initialize the permutation. */
        elimination_order_.resize(ncandidates);
        for (i : 0..ncandidates) {
            elimination_order_[i] = i;
        }

        for (done = false) (done == false) {
            done = permute(elimination_order_);
        } {
            minion = strategic_minions_.append();
            minion^.rankings_ = elimination_order_;
        }
    }

    /*
    quick feasibility test.
    if W has > 1/3 of the votes the election cannot be stolen by a villain.
    */
    void set_safe_from_villain() {
        bloc_map = ^g_runner.bloc_map_;
        nvoters = g_settings.nvoters_;
        winner = g_runner.benham_.winner_;

        wvotes = 0;
        for (it : bloc_map^) {
            which = it^.rankings_[0];
            if (which == winner) {
                wvotes += it^.bloc_.size_;
            }
        }
        safe_from_villain_ = (3*wvotes > nvoters);
    }

    void try_all_challengers() {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;
        winner = g_runner.benham_.winner_;

        println(" Benham strategic voting:");
        for (a_ : 0..ncandidates) {
            /* A cannot be the winner. */
            if (a_ == winner) {
                continue;
            }

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            a_beats_w_ = g_runner.pairwise_.is_winner(a_, winner);

            /* apply the quick feasibility check. */
            if (a_beats_w_ == false) {
                if (safe_from_villain_) {
                    continue;
                }
            }

            /* separate the fixed W>A blocs from the minion A>W blocs. */
            separate_blocs();

            /* pairwise votes don't change when candidates are eliminated. */
            count_fixed_pairwise_votes();

            /*
            quick check.
            A must be able to beat at least one candidate in the final round.
            if A cannot beat any other candidate then we're done.
            */
            unbeatable = count_unbeatable_foes();
            if (unbeatable == ncandidates-1) {
                aname = candidates^[a_].name_;
                println(String + "  " + aname + " has " + unbeatable +
                    " unbeatable foes. " + aname + " cannot be a villain.");
                continue;
            }

            /* debug spam. */
            aname = candidates^[a_].name_;
            s = String + "  " + aname + " is a potential ";
            if (a_beats_w_) {
                s += "hero.";
            } else {
                s += "villain.";
            }
            println(s);
            print_pairwise_margins();

            /* make A the condorcet winner in round 0. */
            try_instant_win();

            /* try everything. */
            elimination_order_.clear();
            try_elimination_order();
        }
    }

    /* separate A>W and W>A blocs. */
    void separate_blocs() {
        bloc_map = ^g_runner.bloc_map_;
        winner = g_runner.benham_.winner_;

        honest_minions_.clear();
        wa_blocs_.clear();
        pool_ = 0;
        for (it : bloc_map^) {
            for (which : it^.rankings_) {
                if (which == a_) {
                    minion = honest_minions_.append();
                    minion^.bmit_ = it;
                    pool_ += it^.bloc_.size_;
                    break;
                }
                if (which == winner) {
                    wa_blocs_.append(it);
                    break;
                }
            }
        }
    }

    void count_fixed_pairwise_votes() {
        ncandidates = g_settings.ncandidates_;

        /* clear vote counts. */
        for (p^ : pairwise_votes_) {
            p^ = 0;
        }

        /* add fixed pairwise votes. */
        for (it : wa_blocs_) {
            for (i : 0..(ncandidates-1)) {
                ci = it^.rankings_[i];
                for (k : (i+1)..ncandidates) {
                    ck = it^.rankings_[k];
                    idx = ci * ncandidates + ck;
                    pairwise_votes_[idx] += it^.bloc_.size_;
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
                /*
                the -1 comes from the tie breaker rule.
                the lower indexed candidate i wins ties.
                the higher indexed candidate k needs an extra vote.
                */
                ikx = i * ncandidates + k;
                kix = k * ncandidates + i;
                diff = pairwise_votes_[ikx] - pairwise_votes_[kix];
                pairwise_votes_[ikx] = diff;
                pairwise_votes_[kix] = - diff - 1;
            }
        }
    }

    void print_pairwise_margins() {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;

        Format fmt;
        fmt.justify_ = kRightJustify;
        fmt.min_width_ = 6;

        println(String + "pool: " + pool_);
        for (i : 0..ncandidates) {
            s = String + candidates^[i].name_ + ":";
            for (k : 0..ncandidates) {
                if (i == k) {
                    s += fmt * "-";
                } else {
                    idx = i * ncandidates + k;
                    margin = pairwise_votes_[idx];
                    s += fmt * margin;
                }
            }
            println(s);
        }
    }

    void try_instant_win() {
        /* villains can never be the condorcet winner in round 0. */
        /*if (a_beats_w_ == false) {
            return;
        }*/

        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;

        aname = candidates^[a_].name_;

        /*
        quick check:
        A cannot be the condorcet winner if there is a candidate
        A cannot beat even with the help of all of the minions.
        */
        nunbeatable = count_unbeatable_foes();
        if (nunbeatable > 0) {
            println(String + "   " + aname + " has " + nunbeatable + " unbeatable foes. "
                + aname + " cannot be the condorcet winner in round 0.");
            return;
        }

        /* determine how many angels the hero needs. */
        lp_.reset();

        /*
        count the fixed votes.
        technically we're counting margins.
        should be okay.
        better because the tie breaker is already applied.
        */
        Vector<LP:Expr> votes;
        votes.resize(ncandidates);
        idx = a_ * ncandidates;
        for (c : 0..ncandidates) {
            votes[c] = pairwise_votes_[idx + c];
        }

        /* add honest minion variables. */
        LP:Expr pool = pool_;
        constraints_.clear();
        for (minion : honest_minions_) {
            /* honest minions are not costly. */
            it = minion^.bmit_;
            name = String + "h" + it^.rankings_.to_string();
            var = lp_.add_var(name, false);
            pool -= var;
            row = constraints_.append();
            row^ = LP:Expr + var + LP:lte + it^.bloc_.size_;

            /* add honest votes for each candidate. */
            before_a = true;
            for (which : it^.rankings_) {
                if (which == a_) {
                    before_a = false;
                    continue;
                }
                if (before_a) {
                    /* subtract votes. */
                    votes[which] -= var;
                } else {
                    /* add votes. */
                    votes[which] += var;
                }
            }
        }

        /* the strategic minion is costly. */
        name = String + "s" + aname;
        var = lp_.add_var(name, true);
        pool -= var;

        /* add strategic votes. */
        for (c : 0..ncandidates) {
            if (c == a_) {
                continue;
            }
            votes[c] += var;
        }

        /* add the honest minion constraints. */
        for (constraint : constraints_) {
            lp_.add_row(constraint);
        }

        /* add the minion pool constraint. */
        pool += LP:Expr + LP:eq + 0;
        lp_.add_row(pool);

        /* add voting requirements. */
        for (c : 0..ncandidates) {
            if (c == a_) {
                continue;
            }
            row = votes[c] + LP:gte + 0;
            lp_.add_row(row);
        }

        /* find a solution and save it. */
        solve_and_save_lp();
        //lp_.print();
    }

    /*
    return the number of eligible candidates A cannot beat
    even with help from all available minions.
    */
    int count_unbeatable_foes(
        int eliminated = 0
    ) {
        ncandidates = g_settings.ncandidates_;

        nunbeatable = 0;
        idx = a_ * ncandidates;
        for (c : 0..ncandidates) {
            if (c == a_) {
                continue;
            }
            bit = 1 << c;
            if (eliminated & bit) {
                continue;
            }
            margin = pairwise_votes_[idx + c];
            surplus = margin + pool_;
            if (surplus < 0) {
                ++nunbeatable;
            }
        }

        return nunbeatable;
    }

    /*
    return all unbeatable foes in a bit field.
    */
    int get_unbeatable_foes(
        int eliminated = 0
    ) {
        ncandidates = g_settings.ncandidates_;

        unbeatable = 0;
        idx = a_ * ncandidates;
        for (c : 0..ncandidates) {
            if (c == a_) {
                continue;
            }
            bit = 1 << c;
            if (eliminated & bit) {
                continue;
            }
            margin = pairwise_votes_[idx + c];
            surplus = margin + pool_;
            if (surplus < 0) {
                unbeatable |= bit;
            }
        }

        return unbeatable;
    }

    void try_elimination_order() {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;

        /* stop condition. */
        neliminated int = elimination_order_.size();
        nspots = ncandidates-2 - neliminated;
        if (nspots <= 0) {
            return;
        }

        /* track eliminated candidates. */
        eliminated = 0;
        for (which : elimination_order_) {
            bit = 1 << which;
            eliminated |= bit;
        }

        /* done if we have more unbeatable foes than spots. */
        nunbeatable = count_unbeatable_foes(eliminated);
        if (nunbeatable > nspots) {
            return;
        }

        /* sometimes we must eliminate an unbeatable foe. */
        unbeatable = get_unbeatable_foes(eliminated);
        beatable = ~unbeatable;

        /* find a candidate to eliminate. */
        for (b : 0..ncandidates) {
            /* can't eliminate A. */
            if (b == a_) {
                continue;
            }

            /* we might have to pick an unbeatable foe. */
            bbit = 1 << b;
            if (nunbeatable == nspots) {
                if (beatable & bbit) {
                    continue;
                }
            }

            /* can't already be eliminated. */
            if (eliminated & bbit) {
                continue;
            }
            eliminated |= bbit;

            /* add B to the elimination order. */
            elimination_order_.append(b);
            bname = candidates^[b].name_;
            println(String + "   " + bname + " is a potential eliminatee: "
                + elimination_order_.to_string());

            /* do the work. */
            test_eliminations_bullies_cw_dive();

            /* pop B. */
            elimination_order_.remove();
            eliminated &= ~bbit;
        }
    }

    /*
    test eliminations.
    then hand off to test bullies cw and dive.
    */
    void test_eliminations_bullies_cw_dive() {
        /*
        ensure the elimination order can be eliminated.
        then dive.
            //try_elimination_order();
        */
        lp_.reset();
        add_honest_vars();
        add_strategic_vars();
        add_honest_var_constraints();
        add_pool_constraint();
        add_elimination_constraints();
        solve_lp();
        lp_.print();
        if (lp_.get_state() == kSolvedIntegral) {
            //test_bullies_cw_dive();
        }
    }

    /*
    one honest minion per voting bloc.
    honest minions are not costly.
    */
    void add_honest_vars() {
        for (minion : honest_minions_) {
            it = minion^.bmit_;
            s = String + "h" + it^.rankings_.to_string();
            minion^.var_ = lp_.add_var(s, false);
        }
    }

    /*
    honest minions limited by bloc size.
    */
    void add_honest_var_constraints() {
        for (minion : honest_minions_) {
            it = minion^.bmit_;
            var LP:Expr = minion^.var_;
            row = var + LP:lte + it^.bloc_.size_;
            lp_.add_row(row);
        }
    }

    /*
    unfortunately we need a pile of strategic variables.
    strategic minions are costly.
    */
    void add_strategic_vars() {
        for (minion : strategic_minions_) {
            name = String + "s" + minion^.rankings_.to_string();
            minion^.var_ = lp_.add_var(name, true);
        }
    }

    /*
    honest minions plus strategic minions equals the pool size.
    */
    void add_pool_constraint() {
        LP:Expr minions;
        /* add honest minions */
        for (minion : honest_minions_) {
            minions += minion^.var_;
        }
        /* add strategic minions */
        for (minion : strategic_minions_) {
            minions += minion^.var_;
        }
        /* add the constraint. */
        row = minions + LP:eq + pool_;
        lp_.add_row(row);
    }

    /*
    every eliminated candidate must have the fewest first place votes.
    */
    void add_elimination_constraints() {
        ncandidates = g_settings.ncandidates_;

        neliminated int = elimination_order_.size();
        eliminated = 0;

        /* test every eliminated candidate. */
        for (i : 0..neliminated) {
            /* count fixed votes. */
            eligible = ~eliminated;
            count_first_place_votes(eligible);

            /* initialize vote counts. */
            votes_.clear();
            votes_.resize(ncandidates);

            /* count fixed votes. */
            for (c : 0..ncandidates) {
                cbit = 1 << c;
                if (eligible & cbit) {
                    votes_[c] += first_place_votes_[c];
                }
            }

            /* count honest minion votes. */
            for (minion : honest_minions_) {
                it = minion^.bmit_;
                for (which : it^.rankings_) {
                    bit = 1 << which;
                    if (eligible & bit) {
                        votes_[which] += minion^.var_;
                        break;
                    }
                }
            }

            /* count strategic minion votes. */
            for (minion : strategic_minions_) {
                for (which : minion^.rankings_) {
                    bit = 1 << which;
                    if (eligible & bit) {
                        votes_[which] += minion^.var_;
                        break;
                    }
                }
            }

            /* remove the eliminated candidate. */
            e = elimination_order_[i];
            ebit = 1 << e;
            eliminated |= ebit;

            /* add the constraints. */
            for (c : 0..ncandidates) {
                cbit = 1 << c;
                if (eliminated & cbit) {
                    continue;
                }

                row = votes_[c] + gt_or_gte(c,e) + votes_[e];
                lp_.add_row(row);
            }
        }
    }

    /*
    A must be the condorcet winner after the last candidate is eliminated.
    */
    void add_cw_constraints() {
        ncandidates = g_settings.ncandidates_;

        /* track eliminated candidates. */
        eliminated = 1 << a_;
        for (which : elimination_order_) {
            bit = 1 << which;
            eliminated |= bit;
        }

        /* initialize the vote counts. */
        votes_.clear();
        votes_.resize(ncandidates);

        /* count the fixed votes. */
        idx = a_ * ncandidates;
        for (c : 0..ncandidates) {
            cbit = 1 << c;
            if (eliminated & cbit) {
                continue;
            }
            votes_[c] += pairwise_votes_[idx + c];
        }

        /* count honest minion votes. */
        for (minion : honest_minions_) {
            it = minion^.bmit_;
            before_a = true;
            for (which : it^.rankings_) {
                if (which == a_) {
                    before_a = false;
                    continue;
                }
                if (before_a) {
                    /* subtract bad votes. */
                    votes_[which] -= minion^.var_;
                } else {
                    /* add good votes. */
                    votes_[which] += minion^.var_;
                }
            }
        }

        /* count strategic minion votes. */
        for (minion : strategic_minions_) {
            before_a = true;
            for (which : minion^.rankings_) {
                if (which == a_) {
                    before_a = false;
                    continue;
                }
                if (before_a) {
                    /* subtract bad votes. */
                    votes_[which] -= minion^.var_;
                } else {
                    /* add good votes. */
                    votes_[which] += minion^.var_;
                }
            }
        }

        /* add the constraints. */
        for (c : 0..ncandidates) {
            cbit = 1 << c;
            if (eliminated & cbit) {
                continue;
            }

            row = votes_[c] + LP:gte + 0;
            lp_.add_row(row);
        }
    }

    /* no longer used. */
    /*
    void try_all_partners() {
        ncandidates = g_settings.ncandidates_;
        winner = g_runner.benham_.winner_;

        for (b : 0..ncandidates) {
            /* B cannot be A or the winner. */
            if (b == a_ || b == winner) {
                continue;
            }

            for (c : 0..ncandidates) {
                /* C cannot be A or B. C can be the winner. */
                if (c == a_ || c == b) {
                    continue;
                }

                /*
                we need to make A win.
                the W>A votes are fixed.
                A>W votes can be changed.
                A wins if A>B and A>C.
                A wins if A>B>C>A pairwise and C has fewest first place votes.
                */
                eligible = (1 << a_) | (1 << b) | (1 << c);
                count_first_place_votes(eligible);

                abx = a_ * ncandidates + b;
                acx = a_ * ncandidates + c;
                bcx = b * ncandidates + c;
                ab_margin = pairwise_votes_[abx];
                ac_margin = pairwise_votes_[acx];
                bc_margin = pairwise_votes_[bcx];
                a_firsts = first_place_votes_[a_];
                b_firsts = first_place_votes_[b];
                c_firsts = first_place_votes_[c];

                /*
                check if A can be condorcet winner.
                make all minions vote ABC (or BAC).
                */
                viable_cw = false;
                if (ab_margin + pool_ >= 0 && ac_margin + pool_ >= 0) {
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
                if (ab_margin + pool_ >= 0 && bc_margin + pool_ >= 0) {
                    a_needs = 0;
                    if (a_firsts <= c_firsts) {
                        a_needs = c_firsts - a_firsts;
                        if (a_ > c) {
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
                    if (a_needs + b_needs <= pool_) {
                        /* tight test. */
                        if (ab_margin + pool_ - 2 * b_needs >= 0) {
                            viable_cycle = true;
                        }
                    }
                }

                if (viable_cw == false && viable_cycle == false) {
                    continue;
                }

                participants_.clear();
                participants_.append(a_);
                participants_.append(b);
                participants_.append(c);
                println(String + "   " + participants_.to_string()
                    + " cw:" + viable_cw + " cycle:" + viable_cycle);

                more = true;
                while (more) {
                    println(String + "    " + participants_.to_string());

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
            lp_.reset();

            /* find a solution. */
            lp_.solve();
            if (a_beats_w) {
                lp_.solve_integral(min_angels_);
            } else {
                lp_.solve_integral(min_minions_);
            }

            /* every solution is better. save it. */
            if (lp_.get_state() == kSolvedIntegral) {
                helpers = lp_.get_minimum();
                update_results(helpers);
            }
        */
    }
    */

    /* count first place votes cast for eligible candidates. */
    void count_first_place_votes(
        int eligible
    ) {
        ncandidates = g_settings.ncandidates_;

        /* clear vote counts. */
        for (p^ : first_place_votes_) {
            p^ = 0;
        }

        /* add fixed first place votes. */
        for (it : wa_blocs_) {
            for (i : 0..ncandidates) {
                which = it^.rankings_[i];
                bit = 1 << which;
                if (eligible & bit) {
                    first_place_votes_[which] += it^.bloc_.size_;
                    break;
                }
            }
        }
    }

    /* solve and save the lp. */
    void solve_and_save_lp() {
        solve_lp();
        if (lp_.get_state() == kSolvedIntegral) {
            z = lp_.get_minimum();
            update_results(z);
        }
    }

    /* solve the lp. */
    void solve_lp() {
        lp_.solve();
        if (a_beats_w_) {
            lp_.solve_integral(min_angels_);
        } else {
            lp_.solve_integral(min_minions_);
        }
    }

    /* save the best result for heros and villains. */
    void update_results(
        int helpers
    ) {
        if (a_beats_w_) {
            if (hero_ < 0 || helpers < min_angels_) {
                hero_ = a_;
                min_angels_ = helpers;
            }
        } else {
            if (villain_ < 0 || helpers < min_minions_) {
                villain_ = a_;
                min_minions_ = helpers;
            }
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

/*
we can eliminate options from the top and from the bottom.
maybe alternate?
*/
