/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
configuration settings.
*/

import slids.string;
import random;
import runner;
import settings;
alias slids;

stdc import {
    void exit(int status);
}

global Settings g_settings;

Primary() {
    _() {
        /* options for choosing primary candidates. */
        field_method_ = kPrimaryFieldNone;
        //field_method_ = kPrimaryFieldFixedNumber;
        //field_method_ = kPrimaryFieldExtras;
        //field_method_ = kPrimaryFieldMultiplier;
        //field_method_ = kPrimaryFieldPowerFunction;

        /*
        fixed number of primary candidates.
        this number will be corrected based on the method by the test runner.
        */
        ncandidates_ = 10;

        /*
        number of extra candidates in the primary.
        */
        nextra_candidates_ = 2;

        /*
        number of primary candidates is proportional to the number of candidates.
        round up.
        */
        scale_ = 1.5;

        /*
        number of primary candidates is a power function of the number of voters.
        intuition says the number should be between the cube root (0.333)
        and the square root (0.5) of the number of voters.
        too few is not a representative statistical distribution of the voters.
        too many takes too long and doesn't help.
        might even hurt.
        default compromise is about 0.4.
        */
        power_ = 0.4;

        /* options for reducing the primary field. */
        //reduction_method_ = kPrimaryReductionFewestFirsts;
        //reduction_method_ = kPrimaryReductionMostLasts;
        reduction_method_ = kPrimaryReductionHybrid;
    }

    ~() {
    }
}

Settings() {
    _() {
        /* number of trials. */
        ntrials_ = 1;
        //ntrials_ = 10;
        //ntrials_ = 30;
        //ntrials_ = 100;
        //ntrials_ = 300;
        //ntrials_ = 1000;
        //ntrials_ = 3*1000;
        //ntrials_ = 10*1000;
        //ntrials_ = 30*1000;

        /* number of voters. */
        //nvoters_ = 20;
        //nvoters_ = 50;
        //nvoters_ = 100;
        nvoters_ = 1000;
        //nvoters_ = 3*1000;
        //nvoters_ = 10*1000;

        /*
        ==tsc==
        most of the settings are read-only.
        this one is the exception.
        it's changed by TestRunner:check_independence().
        meh.
        */
        /* number of candidates. */
        //ncandidates_ = 3;
        //ncandidates_ = 4;
        ncandidates_ = 5;
        //ncandidates_ = 6;
        //ncandidates_ = 7;
        //ncandidates_ = 9;

        /* options for distributing the electorate. */
        //electorate_method_ = kElectorateUniform;
        //electorate_method_ = kElectorateRandom;
        electorate_method_ = kElectorateClusters;

        /* options for clustered method. */
        nclusters_ = ncandidates_ * 2;

        /* options for number of issue dimensions (axes). */
        //naxes_ = 1;
        naxes_ = 2;
        //naxes_ = 3;

        /*
        option for relative weighting of the axes.
        the major axis has a weight of 1.0.
        successive axes are scaled by this factor.
        should be >0.0 and <=1.0.
        intuition says 0.4 would be reasonable.
        this means most real world issues are reasonably correlated.
        and/or the minor issues are less important than the major one.
        which seems to be the case.
        1.0 means we have many uncorrelated issues.
        and they are all equally important.
        which seems a bit of a stretch.
        */
        axis_weight_decay_ = 0.4;
        //axis_weight_decay_ = 1.0;

        /*
        option for how axis weights are applied.
        shared means all voters share the same weights determined by
        the axis weight decay factor.
        cluster means all voters in a cluster share the same weights.
        voter means every voter gets their own custom weights.
        for cluster and voter, the weight for every axis is randomly
        chosen between 0.0 and 1.0.
        the maximum weight is scaled to 1.0.
        */
        axis_weight_method_ = kAxisWeightCluster;

        /*
        the assumption is voters are more radical than candidates.
        we select candidates at random from the voters.
        then we move them towards the middle.
        a dispersion factor of 1.00 means don't move them at all.
        0.00 means move them to the exact center.
        real world estimates for dispersion range from 0.3 to 0.9.
        with best guess around 0.7.
        low dispersion amplifies errors by the electoral method.
        with dispersion around 0.7, plurality satisfaction is 0.0 or negative.
        interesting.
        */
        dispersion_ = 1.0;
        //dispersion_ = 0.7;
        //dispersion_ = 0.3;

        /* option to use a fixed seed for testing. */
        seed_choice_ = 0;
        //seed_choice_ = 1795845576090869032;

        /*
        option to find the theoretical best candidate from the voters.
        this feature is expensive and not used by the art.
        */
        //find_theoretical_best_candidate_ = true;
        find_theoretical_best_candidate_ = false;

        /*
        option to show the electorate distribution.
        this is a bit spammy.
        */
        //show_electorate_distribution_ = true;
        show_electorate_distribution_ = false;

        /*
        option to show the voter blocs.
        this is a bit spammy.
        */
        show_voter_blocs_ = true;
        //show_voter_blocs_ = false;

        /*
        option to show details of all coombs rounds.
        this is a bit spammy.
        */
        //show_coombs_rounds_ = true;
        show_coombs_rounds_ = false;

        /*
        option to find exact or approximate minion counts for voting strategies.
        this can be slow.
        */
        exact_minion_counts_ = false;
        //exact_minion_counts_ = true;

        /*
        option to explain voter strategies for each method
        in the summary.
        */
        //explain_strategies_ = false;
        explain_strategies_ = true;

        /* some functions should sometimes be quiet. */
        quiet_ = true;
    }

    ~() {
    }

    /*
    usage:
    guthrie [option value]...
    guthrie [option=value]...
    examples:
    guthrie ntrials=3 nvoters 1000 show_voter_blocs true
    help:
    guthrie help | --help | h | -h | ? | -?
    list all options:
    guthrie help full | long | all | options

    no spaces around the equals sign =.
    must match name of field exactly.
    no trailing underscore _.
    bool's accept "true" and "false" as well as 0 not-0.
    all options have arguments or error.
    print usage and exit on a parse error.
    */
    void parse_command_line(
        int32 argc,
        (const char[])[] argv
    ) {
        for (i : 1..argc) {
            /* get the option and its value. */
            String option = argv[i];
            String value;
            for (k : 1..option.size()) {
                if (option[k] == '=') {
                    value = option.slice(k+1);
                    option.truncate(k);
                    break;
                }
            }
            if (value.empty()) {
                ++i;
                if (i >= argc) {
                    print_usage();
                    stdc:exit(1);
                }
                value = argv[i];
            }

            /* help is the only option with an optional value. */
            check_help(option, value);

            /* all other options require a value. */
            if (value.empty()) {
                print_usage();
                stdc:exit(1);
            }

            /* set the value of the option. */
            set_value(option, value);
        }
    }

    void check_help(
        String^ option,
        String^ value
    ) {
        if (option^ == "help"
        ||  option^ == "--help"
        ||  option^ == "h"
        ||  option^ == "-h"
        ||  option^ == "?"
        ||  option^ == "-?"
        ) {
            if (value^ == "full"
            ||  value^ == "long"
            ||  value^ == "all"
            ||  value^ == "options"
            ) {
                print_options();
                stdc:exit(0);
            }
            /* error. */
            print_usage();
            stdc:exit(0);
        }
    }

    void print_usage() {
        println("Usage:");
        println("  guthrie [option value]...");
        println("  guthrie [option=value]...");
        println("Example:");
        println("  guthrie ntrials=3 nvoters 1000 show_voter_blocs true");
        println("Help:");
        println("  guthrie help | --help | h | -h | ? | -?");
        println("list all options:");
        println("  guthrie help full | long | all | options.");
    }

    void print_options() {
        println("Options:");
        println(String + "  ntrials (int=" + ntrials_ + "): number of trials.");
        println(String + "  nvoters (int=" + nvoters_ + "): number of voters.");
        println(String + "  ncandidates (int=" + ncandidates_ + "): number of candidates.");
        String electorate_name;
        switch (electorate_method_) {
            kElectorateUniform: { electorate_name = "uniform"; }
            kElectorateRandom: { electorate_name = "random"; }
            kElectorateClusters: { electorate_name = "clusters"; }
        }
        println(String + "  electorate_method (enum=" + electorate_name + "): options for distributing the electorate.");
        println("    uniform | random | clusters");
        println(String + "  nclusters (int=" + nclusters_ + "): options for clustered method.");
        println(String + "  naxes (int=" + naxes_ + "): options for number of issue dimensions (axes).");
        println(String + "  axis_weight_decay (float=" + axis_weight_decay_ + "):");
        println("    option for relative weighting of the axes.");
        println("    the major axis has a weight of 1.0.");
        println("    successive axes are scaled by this factor.");
        println("    should be >0.0 and <=1.0.");
        println("    intuition says 0.4 would be reasonable.");
        println("    this means most real world issues are reasonably correlated.");
        println("    and/or the minor issues are less important than the major one.");
        println("    which seems to be the case.");
        println("    1.0 means we have many uncorrelated issues.");
        println("    and they are all equally important.");
        println("    which seems a bit of a stretch.");
        println(String + "  axis_weight_method (enum=" + axis_weight_method_name(axis_weight_method_) + "):");
        println("    option for how axis weights are applied.");
        println("    shared | cluster | voter");
        println("    shared means all voters share the same weights determined by");
        println("    the axis weight decay factor.");
        println("    cluster means all voters in a cluster share the same weights.");
        println("    voter means every voter gets their own custom weights.");
        println("    for cluster and voter, the weight for every axis is randomly");
        println("    chosen between 0.0 and 1.0.");
        println("    the maximum weight is scaled to 1.0.");
        println(String + "  primary_field_method (enum=" + field_method_name(primary_.field_method_) + "): options for choosing primary candidates.");
        println("    none | fixed_number | extras | multiplier | power_function");
        println(String + "  primary_ncandidates (int=" + primary_.ncandidates_ + "): fixed number of primary candidates.");
        println(String + "  primary_nextra_candidates (int=" + primary_.nextra_candidates_ + "):");
        println("    number of extra candidates in the primary.");
        println("    number of primary candidates is the number of candidates plus this.");
        println(String + "  primary_scale (float=" + primary_.scale_ + "):");
        println("    number of primary candidates is proportional to the number of candidates.");
        println(String + "  primary_power (float=" + primary_.power_ + "):");
        println("    number of primary candidates is a power function of the number of voters.");
        println("    intuition says the number should be between the cube root (0.333)");
        println("    and the square root (0.5) of the number of voters.");
        println("    too few is not a representative statistical distribution of the voters.");
        println("    too many takes too long and doesn't help.");
        println("    might even hurt.");
        println("    default compromise is about 0.4.");
        println(String + "  primary_reduction_method (enum=" + reduction_method_name(primary_.reduction_method_) + "): options for reducing the primary field.");
        println("    fewest_firsts | most_lasts | hybrid");
        println("    fewest_firsts is like instant runoff.");
        println("    most_lasts is like coombs.");
        println("    hybrid alternates between them.");
        println("    if the number to remove is odd,");
        println("    the last one is chosen by whichever has the larger spread.");
        println(String + "  dispersion (float=" + dispersion_ + "):");
        println("    the assumption is voters are more radical than candidates.");
        println("    we select candidates at random from the voters.");
        println("    then we move them towards the middle.");
        println("    a dispersion factor of 1.00 means don't move them at all.");
        println("    0.00 means move them to the exact center.");
        println("    real world estimates for dispersion range from 0.3 to 0.9.");
        println("    with best guess around 0.7.");
        println("    low dispersion amplifies errors by the electoral method.");
        println("    with dispersion around 0.7, plurality satisfaction is 0.0 or negative.");
        println("    interesting.");
        println(String + "  seed_choice (uint64=" + seed_choice_ + "): option to use a fixed seed for testing.");
        println(String + "  find_theoretical_best_candidate (bool=" + find_theoretical_best_candidate_ + "):");
        println("    option to find the theoretical best candidate from the voters.");
        println("    this feature is expensive and not used by the art.");
        println(String + "  show_electorate_distribution (bool=" + show_electorate_distribution_ + "):");
        println("    option to show the electorate distribution.");
        println("    this is a bit spammy.");
        println(String + "  show_voter_blocs (bool=" + show_voter_blocs_ + "):");
        println("    option to show the voter blocs.");
        println("    this is a bit spammy.");
        println(String + "  show_coombs_rounds (bool=" + show_coombs_rounds_ + "):");
        println("    option to show details of all coombs rounds.");
        println("    this is a bit spammy.");
        println(String + "  exact_minion_counts (bool=" + exact_minion_counts_ + "):");
        println("    option to find exact or approximate minion counts for voting strategies.");
        println("    this can be slow.");
        println(String + "  explain_strategies (bool=" + explain_strategies_ + "):");
        println("    option to explain voter strategies for each method");
        println("    in the summary.");
        println(String + "  quiet (bool=" + quiet_ + "): some functions should sometimes be quiet.");
    }

    String axis_weight_method_name(
        AxisWeightMethod axis_weight_method
    ) {
        switch (axis_weight_method) {
            kAxisWeightShared: {
                return "shared";
            }
            kAxisWeightCluster: {
                return "cluster";
            }
            kAxisWeightVoter: {
                return "voter";
            }
        }
        return "<error>";
    }

    String field_method_name(
        PrimaryFieldMethod field_method
    ) {
        switch (field_method) {
            kPrimaryFieldNone: {
                return "none";
            }
            kPrimaryFieldFixedNumber: {
                return "fixed_number";
            }
            kPrimaryFieldExtras: {
                return "extras";
            }
            kPrimaryFieldMultiplier: {
                return "multiplier";
            }
            kPrimaryFieldPowerFunction: {
                return "power_function";
            }
        }
        return "<error>";
    }

    String reduction_method_name(
        PrimaryReductionMethod reduction_method
    ) {
        switch (reduction_method) {
            kPrimaryReductionFewestFirsts: {
                return "fewest_firsts";
            }
            kPrimaryReductionMostLasts: {
                return "most_lasts";
            }
            kPrimaryReductionHybrid: {
                return "hybrid";
            }
        }
        return "<error>";
    }

    void set_value(
        String^ option,
        String^ value
    ) {
        if (option^ == "ntrials") {
            ntrials_ = value^.to_int();
            return;
        }
        if (option^ == "nvoters") {
            nvoters_ = value^.to_int();
            return;
        }
        if (option^ == "ncandidates") {
            ncandidates_ = value^.to_int();
            return;
        }
        if (option^ == "electorate_method") {
            if (value^ == "uniform") {
                electorate_method_ = kElectorateUniform;
                return;
            }
            if (value^ == "random") {
                electorate_method_ = kElectorateRandom;
                return;
            }
            if (value^ == "clusters") {
                electorate_method_ = kElectorateClusters;
                return;
            }
            /* unknown value falls through to the error. */
        }
        if (option^ == "nclusters") {
            nclusters_ = value^.to_int();
            return;
        }
        if (option^ == "naxes") {
            naxes_ = value^.to_int();
            return;
        }
        if (option^ == "axis_weight_decay") {
            axis_weight_decay_ = value^.to_float();
            return;
        }
        if (option^ == "axis_weight_method") {
            if (value^ == "shared") {
                axis_weight_method_ = kAxisWeightShared;
                return;
            }
            if (value^ == "cluster") {
                axis_weight_method_ = kAxisWeightCluster;
                return;
            }
            if (value^ == "voter") {
                axis_weight_method_ = kAxisWeightVoter;
                return;
            }
            /* unknown value falls through to the error. */
        }
        if (option^ == "primary_field_method") {
            if (value^ == "none") {
                primary_.field_method_ = kPrimaryFieldNone;
                return;
            }
            if (value^ == "fixed_number") {
                primary_.field_method_ = kPrimaryFieldFixedNumber;
                return;
            }
            if (value^ == "extras") {
                primary_.field_method_ = kPrimaryFieldExtras;
                return;
            }
            if (value^ == "multiplier") {
                primary_.field_method_ = kPrimaryFieldMultiplier;
                return;
            }
            if (value^ == "power_function") {
                primary_.field_method_ = kPrimaryFieldPowerFunction;
                return;
            }
            /* unknown value falls through to the error. */
        }
        if (option^ == "primary_ncandidates") {
            primary_.ncandidates_ = value^.to_int();
            primary_.field_method_ = kPrimaryFieldFixedNumber;
            return;
        }
        if (option^ == "primary_nextra_candidates") {
            primary_.nextra_candidates_ = value^.to_int();
            primary_.field_method_ = kPrimaryFieldExtras;
            return;
        }
        if (option^ == "primary_scale") {
            primary_.scale_ = value^.to_float();
            primary_.field_method_ = kPrimaryFieldMultiplier;
            return;
        }
        if (option^ == "primary_power") {
            primary_.power_ = value^.to_float();
            primary_.field_method_ = kPrimaryFieldPowerFunction;
            return;
        }
        if (option^ == "primary_reduction_method") {
            if (value^ == "fewest_firsts") {
                primary_.reduction_method_ = kPrimaryReductionFewestFirsts;
                return;
            }
            if (value^ == "most_lasts") {
                primary_.reduction_method_ = kPrimaryReductionMostLasts;
                return;
            }
            if (value^ == "hybrid") {
                primary_.reduction_method_ = kPrimaryReductionHybrid;
                return;
            }
            /* unknown value falls through to the error. */
        }
        if (option^ == "dispersion") {
            dispersion_ = value^.to_float();
            return;
        }
        if (option^ == "seed_choice") {
            seed_choice_ = value^.to_uint64();
            return;
        }
        if (option^ == "find_theoretical_best_candidate") {
            find_theoretical_best_candidate_ = value^.to_bool();
            return;
        }
        if (option^ == "show_electorate_distribution") {
            show_electorate_distribution_ = value^.to_bool();
            return;
        }
        if (option^ == "show_voter_blocs") {
            show_voter_blocs_ = value^.to_bool();
            return;
        }
        if (option^ == "show_coombs_rounds") {
            show_coombs_rounds_ = value^.to_bool();
            return;
        }
        if (option^ == "exact_minion_counts") {
            exact_minion_counts_ = value^.to_bool();
            return;
        }
        if (option^ == "explain_strategies") {
            explain_strategies_ = value^.to_bool();
            return;
        }
        if (option^ == "quiet") {
            quiet_ = value^.to_bool();
            return;
        }

        /* error */
        print_usage();
        stdc:exit(1);
    }

    /* show configuration. */
    void print() {
        seed = rng:get_seed();

        println(String + "Configuration:");
        println(String + " Number trials    : " + ntrials_);
        println(String + " Number voters    : " + nvoters_);
        println(String + " Number candidates: " + ncandidates_);
        if (seed_choice_ == 0) {
            println(String + " Random seed      : " + seed);
        } else {
            println(String + " Fixed seed       : " + seed);
        }
        switch (electorate_method_) {
            kElectorateUniform: {
                println(String + " Electorate       : uniform");
            } kElectorateRandom: {
                println(String + " Electorate       : random");
            } kElectorateClusters: {
                println(String + " Electorate       : clusters (" + nclusters_ + ")");
            }
        }
        if (naxes_ == 1) {
            println(String + " Issue axes       : " + naxes_);
        } else {
            println(String + " Issue axes       : " + naxes_ + " (" + axis_weight_decay_ + ")");
        }
        println(String + " Dispersion       : " + dispersion_);

        println("  - - - - - - - - - - - - - - - - - - - - - - - -");
        println(String + " axis_weight_method              : " + axis_weight_method_name(axis_weight_method_));
        println(String + " primary_field_method            : " + field_method_name(primary_.field_method_));
        println(String + " primary_ncandidates             : " + primary_.ncandidates_);
        println(String + " primary_nextra_candidates       : " + primary_.nextra_candidates_);
        println(String + " primary_scale                   : " + primary_.scale_);
        println(String + " primary_power                   : " + primary_.power_);
        println(String + " primary_reduction_method        : " + reduction_method_name(primary_.reduction_method_));
        println(String + " find_theoretical_best_candidate : " + find_theoretical_best_candidate_);
        println(String + " show_electorate_distribution    : " + show_electorate_distribution_);
        println(String + " show_voter_blocs                : " + show_voter_blocs_);
        println(String + " show_coombs_rounds              : " + show_coombs_rounds_);
        println(String + " exact_minion_counts             : " + exact_minion_counts_);
        println(String + " explain_strategies              : " + explain_strategies_);
        println(String + " quiet                           : " + quiet_);
    }
}
