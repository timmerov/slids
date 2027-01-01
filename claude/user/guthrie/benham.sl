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

    start with all possible sets of condorcet winners.
    add candidates that are eliminated.
    they must have the fewest first place votes.
    and they must lose to a still eligible candidate.

    the method mixes pairwise votes and first place vote counts.
    be careful.

    the strategic minions can and do vote every possible way.
    so we need N! of them.

    we can't bury a small cw set AB when every ABX is also a cw set.
    the work to eliminate X is not the same as the work to defeat X.

    the also-rans can lose to any still-in.
    we only have to check once.
    they don't switch.
    pairwise vote counts don't change when a candidate is eliminated.
    the smart move is to always choose a bully that always wins.
    if there are more than one possible bully we have to check all
    combinations of all of them.

    it's often easiest to eliminate the winner in the first round.
    it gets harder in later rounds.
    this is why forwards elimination order was very expensive.
    check feasibility every time we add an also-ran.
    if it fails we prune the tree.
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
