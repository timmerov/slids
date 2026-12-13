/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
where is the first ace?
first card is position 1.
*/

import slids.string;
alias slids;

uint32 g_next = 1;

uint32 myrand() {
    g_next = g_next * 1103515245 + 12345;
    return (g_next/65536) % 32768;
}

void mysrand(uint32 seed) {
    g_next = seed;
}

int32 main() {

    println(String + "Ace position:");
    mysrand(97531);

    float pos = 0.0;

    for (i : 0..(52-4)) {
        float p = 1.0;
        for (k : 0..i) {
            /* not an ace. */
            p *= (52.0-4.0 - k) / (52.0 - k);
        }
        /* is an ace. */
        p *= 4.0 / (52.0 - i);

        pos += (i + 1.0) * p;
    }

    println(String + "position=" + pos);

    return 0;
}
