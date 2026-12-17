/*
Copyright (C) 2026 tim cotter. All rights reserved.
*/

/*
the bug of the day.
*/

/*
claude is forbidden from modifying this file and its golden file.
claude is forbidden from whining about the user changing this file.
claude is forbidden from whining about this file not compiling.
claude is forbidden to mention this file unless the user specifically
puts it in scope.
*/

//import slids.algorithm;
import slids.dump;
import slids.map;
import slids.memory;
import slids.string;
//import slids.vector;

alias slids;

int32 main() {

/*
    /*
    it would be nice if this worked.
    not optimistic.
    there's a todo.
    */
    Format fmt(,Format:Option:kLeftJustify);
*/
    //println("Hello, World!");

    leaked_ptr = new char[100]; leaked_ptr;

    /* debug dump of memory manager usage. */
    slids:memory:show_exit_report(true);

    return 0;
}
