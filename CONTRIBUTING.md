## If you are reporting bugs

1. Check that you are using the latest version. To build the latest Xash3D FWGS, look at README.md.
2. Check the open issues to make sure your bug is not already reported and closed issues if it reported and fixed. Don't send a bug if it's already been reported.
3. Re-run engine with `-dev 2 -log` arguments, then reproduce the bug and post `engine.log` which can be found in your working directory.
3. Describe the steps to reproduce the bug.
4. Describe which OS and architecture you are using.
6. Attach a screenshot if it will help clarify the situation.

## If you are contributing code

### Which branch?

* We recommend using the `master` branch.

### Third-party libraries

* The philosophy of any Xash Project by Uncle Mike: don't be bloated. We follow it too.
* Adding new libraries are allowed only if there is a REAL reason to use it. It will be nice, if you leave a possibility to remove the new dependency at build-time.
* Adding new dependencies for the Waf Build System is not welcomed.

### Portability level

* Xash3D has it's own crt library. It's recommended to use it. In most cases it's just a wrapper around the standard C library.
* If your feature needs platform-specific code, move it to `engine/platform` and try to implement every supported OS and every supported compiler or at least leave a stub.
* You must put it under the appropriate macro. It's a rule: Xash3D FWGS must compile everywhere. For list of platforms we support, refer to `public/build.h`.

### Code style

* This project uses a mix of Quake's and HLSDK's C/C++ code style convention. If you are unsure, mimic the code around your change.
* Formatting:
  * Tabs for indentation. Spaces for alignment after the first token.
  * Spaces inside parentheses, but not between consecutive ones: `if( !Q_strcmp( a, b ))`.
  * Every brace on its own line.
  * A single statement body may go without braces, but on its own line, never `if( x ) return;`.
  * Don't wrap long lines to fit 80 columns, keep a `Con_Printf( ... )` call on one line.
* Code:
  * The code is C99: declare variables at first use, `for( int i = 0; ... )` is fine. Don't open a `{ }` block just to hold a declaration.
  * Order static functions so they are defined before use, instead of adding a forward declaration.
  * Index arrays explicitly (`d[i*4+0]`) instead of advancing a pointer in the `for()` header.
  * Test `XASH_*` macros from `build.h` with `#if`, not `#ifdef`.
  * Mark helpers that only some configurations use with `MAYBE_UNUSED` instead of wrapping them in `#if`.
  * Prefer generic utilities from libpublic over rolling your own.
  * Avoid magic numbers.
  * While macros are powerful, it's better to avoid overusing them.
* Comments:
  * Don't restate what the code already says, comment only a non-obvious reason.
  * The explanation of a bug fix goes into the commit message, not into a comment.
  * Function banners have the name, a blank line, and, rarely, a description of a non-obvious contract:
    ```c
    /*
    ====================
    Mod_LoadAliasFrames

    stores the poses only once pposeverts is allocated, so run it to count them first
    ====================
    */
    ```
* **ANY** commit message should start from declaring  tags, in the format:
  
  `tag: added some bugs`
  
  `tag: subtag: fixed some features`
  
  The tags can be a:
  * subsystem
  * simple feature name or even just a filename, without the extension.
  Just always keep them the same because it helps keep the commit history clean and messages short.

### Error handling

* Don't use `assert()` or similar macros. They make the same input behave differently depending on the build type.
* For every check, ask what happens when the condition is false:
  * If it can't be false, because the caller guarantees it or the pointer was already dereferenced a line above, don't check.
  * If it can, because the value comes from a file, a save, the network, a game, client or menu DLL, or the user, check it at runtime in every build and recover: print an error and skip the work, return, or use a safe value.
* Report errors with `Con_Printf( S_ERROR "%s: ...\n", __func__, ... )`. Keep per-frame and per-entity paths quiet, they would flood the console.
* Check sizes, counts and offsets read from files and network against the buffer before allocating or indexing, including overflow when adding them up.
* Use `Host_Error` only when the current game can't continue and `Sys_Error` only when the engine can't. Neither of them returns: `Host_Error` aborts the frame, `Sys_Error` quits, and an error raised during shutdown or while handling another error quits immediately.
* End messages with `\n`, neither the print functions nor `Host_Error` and `Sys_Error` add one.

## LLM-based tools usage.

While we wouldn't recommend using any LLM-based (also misleadingly called AI) tools, we understand that they are here to stay.

Whether you're reporting a bug or contributing to the code, you will take complete authorship and responsibility over the provided content, and the same rules will apply to you as for everybody else, so validate the bug report or the patch it before sending it.
