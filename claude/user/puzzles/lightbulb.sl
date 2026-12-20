/*
Copyright (C) 2012-2020 tim cotter. All rights reserved.
*/

/*
here's the problem:
you have 2 light bulbs.
there's a 30 story building.
you must find the highest floor from which a dropped bulb won't break.
and since you are lazy, you want an algorithm that minimizes the worst
case number of stairs you need to climb.

assume:
if a light bulb breaks when dropped from floor N it will break from all higher floors.
if a libht bulb does not break when dropped from floor N it will not break from all lower floors.
a light bulb that does not break is not damaged.
every time we go up a flight of stairs we have to climb back down.
ergo we only track climbing up.
coming back down is free.

setup:
number floors from 0 to N-1.

assumptions:
the cost of dropping a light bulb from floor 0 is 0.
so let's assume that we do that.
and further assume the bulb does not break.
cause if it does we're done.

it's pretty easy to find the number of stairs you need to climb.
but that's pretty useless.
you really need to know where to drop the bulbs.
a list of the floor at which you drop the bulbs is printed.

this problem lends itself well to dynamic programming.
it's recursive.
so we'd be calculating and recalculating functions with the same parameters.
which is dumb.
but...
the list of floor drops is not saved in the cache.
so...
you can either have super fast execution time.
or you can have the full answer.
*/

import slids.algorithm;
import slids.string;
import+ slids.vector;
alias slids;

/**
for tall buildings we call the cost functions many times with the same parameters.
cache the results for 200x speedup.
**/
Cache(
    int cost_ = -1,
    int floor_ = -1
) {
}

LightBulb(
    int n_floors_ = 100,
    bool verbose_ = false,
    bool use_cache_ = true,
    Vector<Cache> cache1_,
    Vector<Cache> cache2_
) {
    void run() {
        init();

        println(String + "How many stairs do you need to climb to find the breaking floor of a "
            + n_floors_ + " story building?");
        int n_stairs = cost2LightBulbs(0);
        println(String + "Answer: " + n_stairs + " flights of stairs.");
        print_floors();
        //print_caches();
    }

    void print_floors() {
        String ss = "Drop bulbs from these floors: 0";

        /**
        bounce between cache2 and cache1.
        updating floor as we go.
        stop when we hit the top floor.

        while we are here, count the maximum number of drops.
        **/
        int max_drops = 0;
        int running_drops = 0;
        int floor = 0;
        int last_printed_floor = 0;
        int top_floor = n_floors_ - 1;
        while () {
            floor = cache2_[floor].floor_;
            if (floor < 0 || floor > top_floor) {
                break;
            }
            /*
            if the first egg breaks here.
            now we have to drop the second egg from every floor
            between the last known good floor and here.
            */
            ++running_drops;
            drops = running_drops + (floor - last_printed_floor);
            max_drops = math:max(max_drops, drops);
            /* print the floor number. */
            ss += String + " " + floor;
            last_printed_floor = floor;

            floor = cache1_[floor].floor_;
            if (floor < 0 || floor > top_floor) {
                break;
            }
            /*
            if the first egg breaks here.
            now we have to drop the second egg from every floor
            between the last known good floor and here.
            */
            ++running_drops;
            drops = running_drops + (floor - last_printed_floor);
            max_drops = math:max(max_drops, drops);
            /* print the floor number. */
            ss += String + " " + floor;
            last_printed_floor = floor;
        }
        if (last_printed_floor != top_floor) {
            ss += String + " " + top_floor;
        }
        println(ss);
        println(String + "Drop bulbs in pairs in the order specified.");
        println(String + "If the first breaks, descend to the lowest unknown floor and drop the second.");
        println(String + "When you have a broken bulb, test all unknown floors in ascending order.");
        println(String + "Maximum number of drops: " + max_drops);
    }

    void print_caches() {
        println(String + "");
        println(String + "cost2LightBulbs:");
        for (i : 0..n_floors_) {
            cache = ^cache2_[i];
            println(String + " " + i + ": cost=" + cache^.cost_ + " floor=" + cache^.floor_);
        }
        println(String + "cost1of2LightBulbs:");
        for (i : 0..n_floors_) {
            cache = ^cache1_[i];
            println(String + " " + i + ": cost=" + cache^.cost_ + " floor=" + cache^.floor_);
        }
    }

    /**
    initialize the answer cache.
    **/
    void init() {
        /**
        the constructor initializes these vector elements to -1,-1.
        **/
        cache1_.resize(n_floors_);
        cache2_.resize(n_floors_);
    }

    /**
    here we are on the ground floor with 2 light bulbs.
    we need to test all floors above highest_good.
    **/
    int cost2LightBulbs(
        int highest_good
    ) {
        /**
        check the cache.
        **/
        if (use_cache_) {
            int answer = cache2_[highest_good].cost_;
            if (answer >= 0) {
                return answer;
            }
        }

        int first_to_test = highest_good + 1;
        int floors_to_test = n_floors_ - first_to_test;

        /**
        special case: we're done.
        no floors remain to be tested.
        no more stairs remain to be climbed.
        **/
        if (floors_to_test <= 0) {
            /*println(String + "(" + highest_good + ") floors_to_test=" + floors_to_test + " answer=0");*/
            return 0;
        }

        /**
        special case: only one floor remains to test.
        **/
        if (floors_to_test == 1) {
            /*println(String + "(" + highest_good + ") floors_to_test=" + floors_to_test + " answer=" + first_to_test);*/
            return first_to_test;
        }

        /**
        special case: two floors remain to test.
        worst case we have to climb up to first_floor_to_test.
        bulb doesn't break.
        climb up one more floor.
        **/
        if (floors_to_test == 2) {
            /*println(String + "(" + highest_good + ") floors_to_test=" + floors_to_test + " answer=" + (first_to_test+1));*/
            return first_to_test + 1;
        }

        /**
        we have 2 light bulbs.
        we know we have at least 3 floors to test.
        try dropping the first bulb from most floors.
        we start with first+1.
        we don't have to test first,
        because if the bulb breaks on first+1...
        then we can test the only remaining floor (first) for free.
        we also don't have to test the last floor.
        because if the bulb does not break on last-1...
        we can test last with the second bulb.
        **/
        int start_test = first_to_test + 1;
        int end_test = n_floors_ - 2;
        int best_answer = 0x7FFFFFFF;
        int best_floor = -1;
        for (i : start_test..<=end_test) {
            /**
            drop the first bulb from floor i.
            case 1:
            if it breaks then we climb down (for free) to
            the first floor and drop the second bulb.
            if that breaks, then we're done at no additional cost.
            so we assume it doesn't break.
            then we climb down to the ground (for free).
            and we can now use the single bulb case.
            **/
            int cost_broke = i + cost1LightBulb(first_to_test+1, i);
            /**
            optimization: calculating this cost is cheap.
            the next cost is expensive.
            if this cost is worse than the best then we can skip it.
            this cost only goes up as i increases.
            so we can skip all the remaining floors.
            **/
            if (cost_broke >= best_answer) {
                break;
            }
            /**
            case 2:
            if it didn't break, then we climb up some of the stairs.
            and drop the second bulb.
            **/
            int cost_good = cost1of2LightBulbs(i);
            /**
            the test answer is the max of the two cases.
            **/
            int test_answer = math:max(cost_broke, cost_good);
            /**
            save the best answer so far.
            **/
            if (best_answer > test_answer) {
                best_answer = test_answer;
                best_floor = i;
                if (verbose_) {
                    println(String + "(" + highest_good + ") floors_to_test=" + floors_to_test
                        + " i=" + i + " cost_broke=" + cost_broke + " cost_good=" + cost_good
                        + " answer=" + best_answer);
                }
            }
        }

        /**
        update the cache.
        **/
        cache = ^cache2_[highest_good];
        cache^.cost_ = best_answer;
        cache^.floor_ = best_floor;

        return best_answer;
    }

    /**
    we are on floor highest_good with one light bulb.
    the other is intact on the ground.
    we have not yet paid the cost of climbing to the current floor.
    which we will combine with the cost of climbing to the drop floor.
    **/
    int cost1of2LightBulbs(
        int highest_good
    ) {
        /**
        check the cache.
        **/
        if (use_cache_) {
            int answer = cache1_[highest_good].cost_;
            if (answer >= 0) {
                return answer;
            }
        }

        /**
        try dropping the bulb from each floor.
        **/
        int first_to_test = highest_good + 1;
        int best_answer = 0x7FFFFFFF;
        int best_floor = -1;
        for (i : first_to_test..n_floors_) {
            /**
            drop the second bulb from floor i.
            case 1:
            if it breaks then climb down to the ground floor (for free).
            and we can use the single bulb case.
            **/
            int cost_broke = i + cost1LightBulb(first_to_test, i);
            /**
            optimization: calculating this cost is cheap.
            the next cost is expensive.
            if this cost is worse than the best then we can skip it.
            this cost only goes up as i increases.
            so we can skip all the remaining floors.
            **/
            if (cost_broke >= best_answer) {
                break;
            }
            /**
            case 2:
            if it didn't break, we climb down to ground floor (for free).
            and we can use the 2 bulb case.
            **/
            int cost_good = i + cost2LightBulbs(i);
            /**
            the test answer is the max of the two cases.
            **/
            int test_answer = math:max(cost_broke, cost_good);
            /**
            save the best answer so far.
            **/
            if (best_answer > test_answer) {
                best_answer = test_answer;
                best_floor = i;
                if (verbose_) {
                    println(String + "(" + highest_good + ") "
                         + " i=" + i + " cost_broke=" + cost_broke + " cost_good=" + cost_good
                         + " answer=" + best_answer);
                }
            }
        }

        /**
        update the cache.
        **/
        cache = ^cache1_[highest_good];
        cache^.cost_ = best_answer;
        cache^.floor_ = best_floor;

        return best_answer;
    }

    /**
    we broke a bulb.
    we have only one left.
    we must test all floors from lowest to highest.
    climbing down after each test.
    **/
    int cost1LightBulb(
        int first_to_test,
        int lowest_bad
    ) {
        /**
        our cost is testing all floors
        minus the cost of testing good floors.
        **/
        int all_floors = cost1LightBulb(lowest_bad);
        int good_floors = cost1LightBulb(first_to_test);
        int answer = all_floors - good_floors;
        return answer;
    }

    /**
    test all floors from the ground floor to highest.
    sum all digits from 0 to <N.
    this has a well-known numerical solution.
    **/
    int cost1LightBulb(
        int n_floors
    ) {
        /** special case: **/
        if (n_floors <= 1) {
            return 0;
        }
        int answer = n_floors * (n_floors - 1) / 2;
        return answer;
    }
}

int main() {

    LightBulb lb;
    lb.run();

    return 0;
}
