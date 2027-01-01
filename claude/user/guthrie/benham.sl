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

void set_data_to_zero<T>(mutable T data) {
    for (p^ : data) {
        p^ = 0;
    }
}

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
            set_data_to_zero(wins);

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
            set_data_to_zero(wins);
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

        //StrategicVoting1 sv;
        StrategicVoting2 sv;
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

StrategicVoting2(
    /* outputs */
    int villain_,
    int min_minions_,
    int hero_,
    int min_angels_,

    /* borrowed items. */
    int ncandidates_,
    int nvoters_,
    int winner_,
    Candidates^ candidates_,
    BlocMap^ bloc_map_,

    /* internals */
    bool safe_from_villain_,
    bool a_beats_w_,
    int a_,
    char aname_,
    int pool_size_,
    int cw_set_,
    LP lp_,
    Vector<BlocMapIter> wa_blocs_,
    HonestMinions honest_minions_,
    StrategicMinions strategic_minions_,
    Vector<int> pairwise_votes_,
    Vector<int> first_place_votes_,
    Vector<int> elimination_order_,
    Vector<int> bullies_,
    Vector<LP:Expr> votes_
) {
    /*
    analyze strategic voting.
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
        ncandidates_ = g_settings.ncandidates_;
        nvoters_ = g_settings.nvoters_;
        winner_ = g_runner.benham_.winner_;
        candidates_ = ^g_runner.candidates_;
        bloc_map_ = ^g_runner.bloc_map_;

        sz = ncandidates_ * ncandidates_;
        pairwise_votes_.resize(sz);
        first_place_votes_.resize(ncandidates_);
        elimination_order_.resize(ncandidates_);
        bullies_.resize(ncandidates_);
        votes_.resize(ncandidates_);

        init_strategic_minions();
    }

    /*
    initialize rankings for strategic minions.
    */
    void init_strategic_minions() {
        /* reserve space. */
        sz = 1;
        for (i : 2..<=ncandidates_) {
            sz *= i;
        }
        strategic_minions_.reserve(sz);

        /* initialize the permutation. */
        elimination_order_.resize(ncandidates_);
        for (i : 0..ncandidates_) {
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
        wvotes = 0;
        for (it : bloc_map_^) {
            which = it^.rankings_[0];
            if (which == winner_) {
                wvotes += it^.bloc_.size_;
            }
        }
        safe_from_villain_ = (3*wvotes > nvoters_);
    }

    void try_all_challengers() {
        //println("  Benham strategic voting:");
        for (a_ : 0..ncandidates_) {
            /* A cannot be the winner. */
            if (a_ == winner_) {
                continue;
            }
            aname_ = candidates_^[a_].name_;

            /*
            if A beats W (the winner) then strategically voting
            to make A the winner is good strategic voting.
            otherwise it's bad strategic voting.
            */
            a_beats_w_ = g_runner.pairwise_.is_winner(a_, winner_);

            /* apply the quick feasibility check. */
            if (a_beats_w_ == false) {
                if (safe_from_villain_) {
                    continue;
                }
            }

            /* separate the fixed W>A blocs from the minion A>W blocs. */
            separate_blocs();

            /* determine the size of the minion pool. */
            set_minion_pool_size();

            /* pairwise votes don't change when candidates are eliminated. */
            count_fixed_pairwise_votes();
            convert_pairwise_votes_to_margins();

            /*
            quick check.
            A must be able to beat at least one candidate in the final round.
            if A cannot beat any other candidate then we're done.
            */
            unbeatable = count_unbeatable_foes();
            if (unbeatable == ncandidates_-1) {
                /*
                println(String + "  " + aname_ + " has " + unbeatable +
                    " unbeatable foes. " + aname_ + " cannot be a villain.");
                */
                continue;
            }

            /* debug spam. */
            /*
            s = String + "   " + aname_ + " is a potential ";
            if (a_beats_w_) {
                s += "hero.";
            } else {
                s += "villain.";
            }
            println(s);
            print_pairwise_margins();
            */

            /* try everything. */
            try_all_cw_sets();
        }
    }

    /* separate W>A and A>W blocs. */
    void separate_blocs() {
        honest_minions_.clear();
        wa_blocs_.clear();
        for (it : bloc_map_^) {
            for (which : it^.rankings_) {
                if (which == winner_) {
                    wa_blocs_.append(it);
                    break;
                }
                if (which == a_) {
                    minion = honest_minions_.append();
                    minion^.bmit_ = it;
                    break;
                }
            }
        }
    }

    /* set the size of the minion pool. */
    void set_minion_pool_size() {
        pool_size_ = 0;
        for (minion : honest_minions_) {
            pool_size_ += minion^.bmit_^.bloc_.size_;
        }
    }

    void count_fixed_pairwise_votes() {
        /* clear vote counts. */
        set_data_to_zero(pairwise_votes_);

        /* add fixed pairwise votes. */
        for (it : wa_blocs_) {
            for (i : 0..(ncandidates_-1)) {
                ci = it^.rankings_[i];
                for (k : (i+1)..ncandidates_) {
                    ck = it^.rankings_[k];
                    idx = ci * ncandidates_ + ck;
                    pairwise_votes_[idx] += it^.bloc_.size_;
                }
            }
        }
    }

    /*
    convert pairwise vote counts to margins and deficits.
    >=0 is how many votes you can lose and still win.
    <0 is how many votes you need to gain in order to win.
    */
    void convert_pairwise_votes_to_margins() {
        for (i : 0..(ncandidates_-1)) {
            for (k : (i+1)..ncandidates_) {
                /*
                the -1 comes from the tie breaker rule.
                the lower indexed candidate i wins ties.
                the higher indexed candidate k needs an extra vote.
                */
                ikx = i * ncandidates_ + k;
                kix = k * ncandidates_ + i;
                diff = pairwise_votes_[ikx] - pairwise_votes_[kix];
                pairwise_votes_[ikx] = diff;
                pairwise_votes_[kix] = - diff - 1;
            }
        }
    }

    void print_pairwise_margins() {
        Format fmt;
        fmt.justify_ = kRightJustify;
        fmt.min_width_ = 6;

        println(String + "pool: " + pool_size_);
        for (i : 0..ncandidates_) {
            s = String + candidates_^[i].name_ + ":";
            for (k : 0..ncandidates_) {
                if (i == k) {
                    s += fmt * "-";
                } else {
                    idx = i * ncandidates_ + k;
                    margin = pairwise_votes_[idx];
                    s += fmt * margin;
                }
            }
            println(s);
        }
    }

    /*
    return the number of eligible candidates A cannot beat
    even with help from all available minions.
    */
    int count_unbeatable_foes(
        int eliminated = 0
    ) {
        unbeatable = get_unbeatable_foes(a_, eliminated);
        nunbeatable = count_bits(unbeatable);
        return nunbeatable;
    }

    /*
    return in a bit field, all foes who cannot be beaten by the opponent.
    even with all the minions in the pool.
    */
    int get_unbeatable_foes(
        int opponent,
        int eliminated
    ) {
        /* ignore opponent. */
        eliminated |= 1 << opponent;

        unbeatable = 0;
        idx = opponent * ncandidates_;
        for (c : 0..ncandidates_) {
            cbit = 1 << c;
            if (eliminated & cbit) {
                continue;
            }
            margin = pairwise_votes_[idx + c];
            surplus = margin + pool_size_;
            if (surplus < 0) {
                unbeatable |= cbit;
            }
        }

        return unbeatable;
    }

    /* return the number of set bits. */
    int count_bits(int set) {
        nbits = 0;
        for (i : 0..ncandidates_) {
            bit = 1 << i;
            if (set & bit) {
                ++nbits;
            }
        }
        return nbits;
    }

    /*
    try all sets where A can be the condorcet winner.
    set size is 2+.
    set may not contain any unbeatable foes.

    we don't need to run LP.
    the strategy vote A first gives the maximum number of votes
    for A in every pairwise matchup.
    either it's enough, and A could be the condorcet winner.
    or it's not enough and A cannot be the condorcet winner.
    */
    void try_all_cw_sets() {
        int nsets = 1 << ncandidates_;
        abit = 1 << a_;

        /* get the unbeatable foes. */
        unbeatable = get_unbeatable_foes(a_, 0);

        /* run through all possible sets. */
        for (set : 0..nsets) {
            /* set must include A. */
            if ((set & abit) == 0) {
                /* jump ahead to a set that does contain A. */
                set += abit - 1;
                continue;
            }

            /* the set must have at least two members. */
            set_size = count_bits(set);
            if (set_size < 2) {
                continue;
            }

            /* the set may not contain unbeatable foes. */
            no_win = (set & unbeatable);
            if (no_win) {
                continue;
            }

            cw_set_ = set;
            /*
            s = set_to_string(set);
            println(String + "    cw set: " + s);
            */

            /* clear the eliminiation order and reset bullies. */
            elimination_order_.clear();
            reset_bullies();

            /*
            find solutions with this cw set.
            if the set is full then we go directly to finding a solution.
            because we can't eliminate any more candidates.
            */
            if (set_size >= ncandidates_) {
                try_for_solution();
            } else {
                try_adding_eliminee();
            }
        }
    }

    /*
    assume: includes A and size is 2+.
    only need to check if no unbeatables.
    */
    bool is_set_cw(int set) {
        unbeatable = get_unbeatable_foes(a_, 0);
        if (set & unbeatable) {
            return false;
        }
        return true;
    }

    /*
    add candidates one at a time until we fail or find a solution.
    */
    void try_adding_eliminee() {
        ineligible = get_working_set();
        set_size = count_bits(ineligible);
        if (set_size >= ncandidates_) {
            /* stop condition. */
            /*
            cw = set_to_string(cw_set_);
            e = elimination_order_.to_string();
            b = bullies_.to_string();
            println(String + "       final: " + cw + "+" + e + " bullies: " + b);
            */
            return;
        }

        /* add every eligible candidate. */
        for (c : 0..ncandidates_) {
            cbit = 1 << c;
            if (ineligible & cbit) {
                continue;
            }

            /* add the candidate. */
            elimination_order_.append(c);
            //print_cw_set_eliminees();

            /* try adding a bully for this candidate. */
            try_adding_bully();

            /* remove the candidate. */
            elimination_order_.remove();
        }
    }

    /* return the cw set plus the eliminated candiddates. */
    int get_working_set() {
        /* track ineligible candidates. */
        set = cw_set_;
        for (which : elimination_order_) {
            bit = 1 << which;
            set |= bit;
        }
        return set;
    }

    /* set all bullies to -1 'X'. */
    void reset_bullies() {
        for (c : 0..ncandidates_) {
            bullies_[c] = -1;
        }
    }

    void print_cw_set_eliminees() {
        set = get_working_set();
        s = set_to_string(set);
        println(String + "     order: " + s);
    }

    String set_to_string(
        int set
    ) {
        String s = aname_;
        for (c : 0..ncandidates_) {
            if (c == a_) {
                continue;
            }
            cbit = 1 << c;
            if (set & cbit) {
                s += candidates_^[c].name_;
            }
        }
        return s;
    }

    /*
    pick a bully for the eliminee.
    the eliminee will have the same bully forever.
    we only need to test it once.
    pick an always-wins bully if there is one.
    skip never-wins bullies if there are any.

    the first eliminee has special rules:
    if the cw set plus the eliminee is also a cw set
    then the bully cannot be A.

    we fail if there are no bullies.
    */
    void try_adding_bully() {
        /* get the eliminee. */
        neliminees int = elimination_order_.size();
        e = elimination_order_[neliminees-1];

        /* the bully must be from the cw set... */
        bully_set = cw_set_;

        /*
        or is any candidate that will be eliminated after this one.
        the last candidate will be eliminated first.
        the first candidate will be eliminated last.
        */
        for (i : 0..(neliminees-1)) {
            c = elimination_order_[i];
            cbit = 1 << c;
            bully_set |= cbit;
        }

        /* maybe remove A. */
        if (neliminees == 1) {
            ebit = 1 << e;
            test_set = bully_set | ebit;
            is_cw = is_set_cw(test_set);
            if (is_cw) {
                abit = 1 << a_;
                bully_set &= ~abit;
            }
        }

        /* check all bullies. */
        for (b : 0..ncandidates_) {
            bbit = 1 << b;
            if ((bbit & bully_set) == 0) {
                continue;
            }

            /*
            if the bully always loses, remove it from the set.
            */
            idx = b * ncandidates_ + e;
            margin = pairwise_votes_[idx];
            surplus = margin + pool_size_;
            if (surplus < 0) {
                bully_set &= ~bbit;
                continue;
            }

            /*
            if the bully always wins, choose them.
            */
            surplus = margin - pool_size_;
            if (surplus >= 0) {
                bully_set = bbit;
                break;
            }
        }

        for (b : 0..ncandidates_) {
            bbit = 1 << b;
            if ((bully_set & bbit) == 0) {
                continue;
            }

            /* add the bully to the list. */
            bullies_[e] = b;

            /*
            bstr = bullies_.to_string();
            println(String + "      bullies: " + bstr);
            */

            /* solve it! */
            try_for_solution();
        }

        /* remove the bully from the list. */
        bullies_[e] = -1;
    }

    /*
    build the lp.
    solve it.
    if the elimination order is full, save the results.
    if the partial order passes then add another eliminee.
    */
    void try_for_solution() {
        lp_.reset();
        add_honest_vars();
        add_strategic_vars();
        add_honest_var_constraints();
        add_pool_constraint();
        add_elimination_constraints();
        add_bully_constraints();
        add_cw_constraints();

        /* solve and save results if this is the working set is full. */
        set = get_working_set();
        set_size = count_bits(set);
        if (set_size >= ncandidates_) {
            solve_and_save_lp();
        } else {
            solve_lp();
        }

        /* check and dive. */
        success = (lp_.get_state() == kSolvedIntegral);
        if (success) {
            try_adding_eliminee();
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
        row = minions + LP:eq + pool_size_;
        lp_.add_row(row);
    }

    /*
    every eliminated candidate must have the fewest first place votes.
    the candidate at index 0 is eliminated last.
    the last candidate in the order is eliminated first.
    */
    void add_elimination_constraints() {
        neliminated int = elimination_order_.size();

        /* track eliminated candidates. */
        set = get_working_set();
        eliminated = ~set;

        /* test every eliminated candidate in reverse order. */
        for (i : (neliminated-1)..>=0) {
            /* count fixed votes. */
            eligible = ~eliminated;
            count_first_place_votes(eligible);

            /* initialize vote counts. */
            votes_.clear();
            votes_.resize(ncandidates_);

            /* count fixed votes. */
            for (c : 0..ncandidates_) {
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
            for (c : 0..ncandidates_) {
                cbit = 1 << c;
                if (eliminated & cbit) {
                    continue;
                }

                row = votes_[c] + gt_or_gte(c,e) + votes_[e];
                lp_.add_row(row);
            }
        }
    }

    /* count first place votes cast for eligible candidates. */
    void count_first_place_votes(
        int eligible
    ) {
        /* clear vote counts. */
        set_data_to_zero(first_place_votes_);

        /* add fixed first place votes. */
        for (it : wa_blocs_) {
            for (i : 0..ncandidates_) {
                which = it^.rankings_[i];
                bit = 1 << which;
                if (eligible & bit) {
                    first_place_votes_[which] += it^.bloc_.size_;
                    break;
                }
            }
        }
    }

    /*
    every eliminated candidate must lose to their bully.
    */
    void add_bully_constraints() {
        /* for every victim. */
        for (victim : elimination_order_) {
            bully = bullies_[victim];

            /* initialize the vote counts. */
            LP:Expr bully_votes;

            /* count fixed votes for the bully. */
            idx = bully * ncandidates_ + victim;
            bully_votes += pairwise_votes_[idx];

            /* count honest minion votes for/against the bully. */
            for (minion : honest_minions_) {
                it = minion^.bmit_;
                for (which : it^.rankings_) {
                    if (which == bully) {
                        bully_votes += minion^.var_;
                        break;
                    }
                    if (which == victim) {
                        bully_votes -= minion^.var_;
                        break;
                    }
                }
            }

            /* count strategic minion votes for/against the bully. */
            for (minion : strategic_minions_) {
                for (which : minion^.rankings_) {
                    if (which == bully) {
                        bully_votes += minion^.var_;
                        break;
                    }
                    if (which == victim) {
                        bully_votes -= minion^.var_;
                        break;
                    }
                }
            }

            /* add the constraint: bully must beat victim. */
            row = bully_votes + LP:gte + 0;
            lp_.add_row(row);
        }
    }

    /*
    A must be the winner of the cw set.
    */
    void add_cw_constraints() {

        /* track eliminated candidates. */
        eliminated = ~cw_set_;

        /* initialize the vote counts. */
        votes_.clear();
        votes_.resize(ncandidates_);

        /* count the fixed votes. */
        idx = a_ * ncandidates_;
        for (c : 0..ncandidates_) {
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
        for (c : 0..ncandidates_) {
            cbit = 1 << c;
            if (eliminated & cbit) {
                continue;
            }

            row = votes_[c] + LP:gte + 0;
            lp_.add_row(row);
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

StrategicVoting1(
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
    StrategicMinions strategic_minions_,
    Vector<int> bullies_
) {
    /*
    analyze strategic voting.

    ==tsc== comment out of date.

    this is a blinkin' mess.
    it mixes pairwise vote counts with first place vote counts.
    be careful.

    pick a partial elimination order.
    so far, so good.
    make sure the eliminated candidate in each round has the fewest first place votes.
    yes, easy.
    now is a good time to test the solve.
    if it fails all elimination orders starting with this sequence will fail.
    bail immediately. go to the next elimination order.
    ok.
    continuing...
    make sure no candidate is the condorcet winner in any elimination round.
    wait, what? not the cw? lp doesn't do or. shit.
    we need to pick one bully candidate per elegible candidate that pairwise beats the mark.
    worse, we need to try all possible bullies.
    we can skip bullies that can't possibly beat the eliminated candidate.
    two candidates can't directly bully each other: B bullies C. C cannot bully B.
    we need to assign and test bullies in the first round.
    we don't need to test bullies that can't possibly lose to the eliminated candidate.
    we can re-use the same bully in subsequent rounds.
    unless the bully was eliminated.
    then we need to pick a new one and test it.
    frick. yeah.
    it might be worthwhile to test the bullies every round.
    if no bully can be found for any candidate then bail.
    sigh.
    ensure A is the condorcet winner.
    if so, save.
    easy.
    we're not done yet.
    even if A!=CW we still extend the elimination order and recurse.
    oh god. yeah.

    lemme count here...
    2^N elimination orders.
    N candidates have N possible bullies.
    that's like N-1^N.
    by round we need N*N-1 + N-1*N-2 + ... + 2*1

    it's worse.
    how can it get worse?
    we pretty much need all N! possible strategic voters.
    oh.
    at least we can pre-generate the rankings.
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
        bullies_.resize(sz);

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
        //candidates = ^g_runner.candidates_;
        winner = g_runner.benham_.winner_;

        //println(" Benham strategic voting:");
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
                /*
                aname = candidates^[a_].name_;
                println(String + "  " + aname + " has " + unbeatable +
                    " unbeatable foes. " + aname + " cannot be a villain.");
                */
                continue;
            }

            /* debug spam. */
            /*
            aname = candidates^[a_].name_;
            s = String + "  " + aname + " is a potential ";
            if (a_beats_w_) {
                s += "hero.";
            } else {
                s += "villain.";
            }
            println(s);
            print_pairwise_margins();
            */

            /* make A the condorcet winner in round 0. */
            try_instant_win();

            /*
            reset the elimination order.
            clear the bully list.
            */
            elimination_order_.clear();
            for (p^ : bullies_) {
                p^ = -1;
            }

            /* try everything. */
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
            /*
            println(String + "   " + aname + " has " + nunbeatable + " unbeatable foes. "
                + aname + " cannot be the condorcet winner in round 0.");
            */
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

    void try_elimination_order() {
        ncandidates = g_settings.ncandidates_;
        //candidates = ^g_runner.candidates_;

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
        unbeatable = get_unbeatable_foes(a_, eliminated);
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
            /*
            bname = candidates^[b].name_;
            println(String + "   " + bname + " is a potential eliminee: "
                + elimination_order_.to_string());
            */

            /* clear this round's bullies. */
            for (i : 0..ncandidates) {
                set_victims_bully(i, -1);
            }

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
        */
        lp_.reset();
        add_honest_vars();
        add_strategic_vars();
        add_honest_var_constraints();
        add_pool_constraint();
        add_elimination_constraints();
        solve_lp();

        success = (lp_.get_state() == kSolvedIntegral);
        //println(String + "    prefix test: " + success);

        if (success) {
            test_bullies_cw_dive();
        }
    }

    /*
    find the first candidate who needs a bully.
    find a suitable bully.
    recurse.
    cycle through all eligible bullies.
    bail if no bully was found.
    */
    bool test_bullies_cw_dive(
        int start_victim = 0
    ) {
        ncandidates = g_settings.ncandidates_;
        candidates = ^g_runner.candidates_;

        /* stop condition. */
        if (start_victim >= ncandidates) {
            /*
            we have found bullies for all candidates.
            dive!
            */
            success = test_cw_dive();
            return success;
        }

        /*
        track previously eliminated candidates.
        keep the current eliminate-ee.
        */
        eliminated = 0;
        neliminated int = elimination_order_.size();
        for (i : 0..(neliminated-1)) {
            which = elimination_order_[i];
            bit = 1 << which;
            eliminated |= bit;
        }

        /* everyone eliminated. */
        no_bullies = (1 << ncandidates) - 1;

        /* find the first candidate with a bully. */
        for (victim : start_victim..ncandidates) {
            /* A does not need a bully. */
            if (victim == a_) {
                continue;
            }

            /* skip eliminated candidates. */
            vbit = 1 << victim;
            if (eliminated & vbit) {
                continue;
            }

            /*
            if this victim has a bully from a previous round.
            and that bully is still eligible.
            then keep it.
            go to the next victim.
            */
            if (neliminated > 1) {
                idx = (neliminated - 2) * ncandidates + victim;
                bully = bullies_[idx];
                if (bully >= 0) {
                    bbit = 1 << bully;
                    eligible = ~eliminated;
                    if (eligible & bbit) {
                        /* keep this bully. */
                        set_victims_bully(victim, bully);

                        /* go to the next victim. */
                        success = test_bullies_cw_dive(victim + 1);

                        /* update bully list. */
                        set_victims_bully(victim, -1);
                        return success;
                    }
                }
                else {
                    vname = candidates^[victim].name_;
                    println(String + "==tsc== error: victim " + vname +
                        " has no bully from previous round " + (neliminated-1));
                }
            }

            /*
            if this victim has a bully that always wins we're done.
            we can advance to the next victim.
            */
            big_bully = find_bully_always_wins(victim, eliminated);
            if (big_bully >= 0) {
                /* update bully list. */
                set_victims_bully(victim, big_bully);

                /* go to the next victim. */
                success = test_bullies_cw_dive(victim + 1);

                /* update bully list. */
                set_victims_bully(victim, -1);
                return success;
            }

            /* the current candidate cannot be their own bully. */
            not_bully = eliminated | vbit;

            /* the victim cannot be bullied by someone they've bullied. */
            victims_victims = find_victims(victim /*is a bully*/);
            not_bully |= victims_victims;

            /* the bully must be able to beat the victim pairwise. */
            wimps = get_harmless_foes(victim, eliminated);
            not_bully |= wimps;

            /* this candidate has no eligible bullies. bail. */
            if (not_bully == no_bullies) {
                return false;
            }

            /* cycle through all possible bullies. */
            a_bully_succeeded = false;
            for (bully : 0..ncandidates) {
                bbit = 1 << bully;
                if (not_bully & bbit) {
                    continue;
                }

                /*
                vname = candidates^[victim].name_;
                bname = candidates^[bully].name_;
                println(String + "     " + vname + " is bullied by " + bname + ".");
                */

                /* update bully list. */
                set_victims_bully(victim, bully);

                /* go to the next victim. */
                success = test_bullies_cw_dive(victim + 1);

                /* update bully list. */
                set_victims_bully(victim, -1);

                /*
                failure means a later victim has no bullies.
                this could be because our bully choice eliminated theirs.
                keep trying our bullies.
                */
                if (success) {
                    a_bully_succeeded = true;
                }
            }

            /*
            fail when all of our bullies cause all of theirs to fail.
            */
            return a_bully_succeeded;
        }

        /* only eliminated candidates remain. */
        success = test_cw_dive();
        return success;
    }

    /*
    ensure A is the condorcet winner.
    and dive!
    oddly,
    we don't care if there is a solution - there might be a better solution.
    we don't care if there is no solution - we might find a solution.
    */
    bool test_cw_dive() {
        /*
        build the lp with the bully constraints.
        solve.
        bail if no solution.
        */
        lp_.reset();
        add_honest_vars();
        add_strategic_vars();
        add_honest_var_constraints();
        add_pool_constraint();
        add_elimination_constraints();
        add_bully_constraints();
        solve_lp();
        success = (lp_.get_state() == kSolvedIntegral);
        if (success == false) {
            return false;
        }

        /*
        build the lp again.
        add the condorcet winner constraints.
        solve and save.
        dive regardless of result.
        */
        lp_.reset();
        add_honest_vars();
        add_strategic_vars();
        add_honest_var_constraints();
        add_pool_constraint();
        add_elimination_constraints();
        add_bully_constraints();
        add_cw_constraints();
        solve_and_save_lp();

        /*
        success = (lp_.get_state() == kSolvedIntegral);
        println(String + "    cw test: " + success);
        */

        /* dive! */
        try_elimination_order();

        return true;
    }

    /*
    every candidate must lose to their bully every round.
    */
    void add_bully_constraints() {
        ncandidates = g_settings.ncandidates_;

        /* this round number. */
        neliminated int = elimination_order_.size();
        this_round = neliminated - 1;

        /* A does not need a bully. */
        eliminated = 1 << a_;

        /* check bully for every round. */
        for (round : 0..<=this_round) {

            /* check bully for every victim. */
            for (victim : 0..ncandidates) {
                last_bully = -1;

                /* skip eliminated candidates. */
                vbit = 1 << victim;
                if (eliminated & vbit) {
                    continue;
                }

                /* find the victim's bully. */
                idx = round * ncandidates + victim;
                bully = bullies_[idx];

                /* check the bully from last round. */
                if (round > 0) {
                    idx -= ncandidates;
                    last_bully = bullies_[idx];

                    /* same bully. already checked. */
                    if (bully == last_bully) {
                        continue;
                    }
                }

                /* initialize the vote counts. */
                LP:Expr bully_votes;

                /* count fixed votes for the bully. */
                idx = bully * ncandidates + victim;
                bully_votes += pairwise_votes_[idx];

                /* count honest minion votes for/against the bully. */
                for (minion : honest_minions_) {
                    it = minion^.bmit_;
                    for (which : it^.rankings_) {
                        if (which == victim) {
                            bully_votes -= minion^.var_;
                            break;
                        }
                        if (which == bully) {
                            bully_votes += minion^.var_;
                            break;
                        }
                    }
                }

                /* count strategic minion votes for/against the bully. */
                for (minion : strategic_minions_) {
                    for (which : minion^.rankings_) {
                        if (which == victim) {
                            bully_votes -= minion^.var_;
                            break;
                        }
                        if (which == bully) {
                            bully_votes += minion^.var_;
                            break;
                        }
                    }
                }

                /* add the constraint: bully must beat victim. */
                row = bully_votes + LP:gte + 0;
                lp_.add_row(row);
            }

            /* update eliminated candidates. */
            which = elimination_order_[round];
            bit = 1 << which;
            eliminated |= bit;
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

    /*
    set the victim's bully.
    */
    void set_victims_bully(
        int victim,
        int bully
    ) {
        ncandidates = g_settings.ncandidates_;

        round int = elimination_order_.size() - 1;
        if (round < 0 || round >= ncandidates) {
            return;
        }

        idx = round * ncandidates + victim;
        bullies_[idx] = bully;
    }

    /*
    find the first bully that always beats the victim.
    assume the victim is eliminated.
    */
    int find_bully_always_wins(
        int victim,
        int eliminated
    ) {
        ncandidates = g_settings.ncandidates_;

        /* eliminate the victim. */
        bit = 1 << victim;
        eliminated |= bit;

        /* search candidates. */
        idx = victim * ncandidates;
        for (bully : 0..ncandidates) {
            bit = 1 << bully;
            if (eliminated & bit) {
                continue;
            }
            margin = pairwise_votes_[idx + bully];
            surplus = margin + pool_;
            if (surplus < 0) {
                return bully;
            }
        }

        return -1;
    }

    /*
    find victims bullies by the bully.
    in this round or in previous rounds.
    */
    int find_victims(
        int bully
    ) {
        ncandidates = g_settings.ncandidates_;

        victims = 0;
        neliminated int = elimination_order_.size();
        this_round = neliminated - 1;

        /* find victims from previous rounds. */
        for (round : 0..this_round) {
            for (victim : 0..ncandidates) {
                idx = round * ncandidates + victim;
                b = bullies_[idx];
                if (b == bully) {
                    vbit = 1 << victim;
                    victims |= vbit;
                }
            }
        }

        /* find victims from this round. */
        for (victim : 0..bully) {
            idx = this_round * ncandidates + victim;
            b = bullies_[idx];
            if (b == bully) {
                vbit = 1 << victim;
                victims |= vbit;
            }
        }

        return victims;
    }

    /*
    return in a bit field, all foes who cannot be beaten by the opponent.
    even with all the minions in the pool.
    */
    int get_unbeatable_foes(
        int opponent,
        int eliminated
    ) {
        ncandidates = g_settings.ncandidates_;

        /* ignore opponent. */
        eliminated |= 1 << opponent;

        unbeatable = 0;
        idx = opponent * ncandidates;
        for (c : 0..ncandidates) {
            cbit = 1 << c;
            if (eliminated & cbit) {
                continue;
            }
            margin = pairwise_votes_[idx + c];
            surplus = margin + pool_;
            if (surplus < 0) {
                unbeatable |= cbit;
            }
        }

        return unbeatable;
    }

    /*
    return in a bit field, all foes who cannot beat the opponent.
    even with all the minions in the pool.
    */
    int get_harmless_foes(
        int opponent,
        int eliminated
    ) {
        ncandidates = g_settings.ncandidates_;

        /* ignore opponent. */
        eliminated |= 1 << opponent;

        harmless = 0;
        for (c : 0..ncandidates) {
            cbit = 1 << c;
            if (eliminated & cbit) {
                continue;
            }
            idx = c * ncandidates + opponent;
            margin = pairwise_votes_[idx];
            surplus = margin + pool_;
            if (surplus < 0) {
                harmless |= cbit;
            }
        }

        return harmless;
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
this can be pretty slow.
the CW needs to be eliminated.
it might be possible to eiliminate them first.
but it only gets more difficult as more candidates are eliminated.
we might have to check every possible combination that ends in C.
useless work.

new plan:
step 1: find all CW sets: contains A, size 2+, no unbeatable foes.
no LP needed.
step 2: for each set: ABC
append eliminees: ABC+D
D must have the fewest first place votes. (constraint)
D must have a bully otherwise D could be CW.
D must have a bully from ABC.
if D is first then D cannot be bullied by A.
otherwise duplicating work by CW set ABCD.
but not later eliminees cause the work isn't the same.
eliminate D vs defeat D.
always pick any gimme.
otherwise try all non-gimmes. (constraint)

we don't bury sets.
if ABX are all CW...
it might be cheaper to let there be an ABC cycle and eliminate C.

the structure of the rest is kinda similar to the bottom up method.
the elimination order is reversed.
the bully tests are much simpler.
victims have one bully for the whole process.
the number of choices for bully is small.

when we add a candidate D to the set...
D must have at least one potential bully - otherwise prune.
must be able to eliminate D - otherwise prune.
choose bully and dive.

i think we still need N! strategic minions.
5! is manageable.
many columns will be identical.
might just let the solver merge them.
*/
