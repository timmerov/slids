/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
test harness for comparing guthrie voting to other methods.
*/

import slids.memory;
import runner;
import settings;

int32 main(int32 argc, (const char[])[] argv) {

    /* debug dump of memory manager usage. */
    //slids:memory:show_exit_report(true);

    g_settings.parse_command_line(argc, argv);
    g_runner.run();

    return 0;
}
