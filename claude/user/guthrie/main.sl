/*
Copyright (C) 2012-2026 tim cotter. All rights reserved.
*/

/*
test harness for comparing guthrie voting to other methods.
*/

import runner;
import settings;

//import slids.linpro;

int32 main(int32 argc, (const char[])[] argv) {

    g_settings.parse_command_line(argc, argv);
    g_runner.run();
/*
    slids:LP_run_test();
*/

    return 0;
}
