# nTabs

Several documents and Ndless programs open at once on the TI-Nspire CX II-T (TI-OS 6.4.0.74, Ndless r2023), and two documents on one screen.

* Opening or making a document no longer closes the one before.
* **Ctrl+Tab** goes to the last one. Hold Ctrl to see all of them: Tab next, Del closes, **S** puts the chosen document next to this one; again: one above the other; again: off.
* On a split screen a click or Ctrl+Tab changes sides. The blue line shows which side has the keys.
* Programs that live beside TI-OS (nLayer's, nTune) are never stopped: only their screen closes, and Ctrl+Tab opens it again.
* In any other Ndless program Ctrl+Tab stops it where it is. Ctrl+Tab back, and it goes on. Del on a program ends it at once, also one that hangs.

## Install

Copy `ntabs.tns` from the [newest release](https://github.com/rcdri/ntabs/releases/latest) to the calculator and open it. A copy in `ndless/startup` starts it with Ndless. Restart the calculator before putting a new version on it: unloading loses the documents that are not on the screen.

Opening `ntabs.tns` by hand shows the status, even if nTabs is already running. Automatic startup is silent. To test switching, open two different saved documents, hold Ctrl and tap Tab. Keep Ctrl down to see the switcher.

You can leave nDrive in `ndless/startup` and open nTabs by hand. nDrive runs in the background. Use Ctrl+U for its status.

Persistent Ndless r2023 can suppress the save prompt. nTabs leaves that setting alone. **Save your work explicitly before closing documents or restarting.** If nTabs reports a changed instruction, include the address, value and Ndless revision when reporting the problem.

Limits: documents that are open but not saved are lost when the calculator restarts. A program made for the old display (compatibility mode) or one that switches fast interrupts off
cannot be paused. Not while a menu or dialog is open.

Tested in an emulator only, not yet on a calculator.

Build: `git clone --recursive`, then with the [CMake Ndless SDK](https://github.com/giraf-fe/ndless-sdk-cmake) in `$SDK`:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=$SDK \
  -DCMAKE_TOOLCHAIN_FILE=$SDK/share/ndless/cmake/TI-Nspire-Toolchain.cmake
cmake --build build
```

It uses [nLayer](https://github.com/rcdri/nLayer) (`nlayer/`). How it works stands at the top of `src/docs.c` and `src/progs.c`.
