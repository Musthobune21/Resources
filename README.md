# Neko Project II 0.86 kai (Usermod -> User Modified Version)
Jan <F10>1, 2027<br>

## Build

- Termux/linux

``` bash
$ cd NP2kai-UserMod
$ cmake -S . -B build_termux -DUSE_NETWORK=ON   -DUSE_SLIRP=ON -DCMAKE_PREFIX_PATH=$PREFIX   -DBUILD_WX=OFF   -DBUILD_SDL=ON   -DUSE_SDL=3
$ cmake --build build_termux -j4
```

- Other System: See ORIGINAL.md

## What is modified

- easy net function. (Use libvdeslirp)
- easy midi output. (TODO)
- AI is used to improve the code performance

## EasyNet Usage

1. default gateway(fixed) : 10.0.2.2
2. default IP(flexible): 10.0.2.15
3. default DNS(fixed): 10.0.2.3
4. default mask(fixed): 225.225.225.0

- before launching , you must set the environmental variables like:

``` bash
$ export NP2KAI_FWD="2323:23,5000:5000"
$ export NP2KAI_FWD_HOST=any #or 'loopback'
$ export NP2KAI_GUEST_IP=10.0.2.15

```
^
store them in the .rc file for your shell.

- or write them into np21kai.cfg without 'export'(2027 JAN 1st)

this way , you can use the Ethernet without a TAP device.

## Thanks to

- AZO234/NP2kai <br>
  [GitHub - Neko Project II kai](https://github.com/AZO234/NP2kai)
- SimK98/np21w <br>
  [GitHub - PC-9800 Series Emulator Neko Project 21/W](https://github.com/SimK98/np21w)
- awemorris/qemu-pc98 <br>
  [GitHub -  QEMU-11.0 with PC-9821 patch.](https://github.com/awemorris/qemu-pc98)
- virtualsquare/libvdeslirp <br>
  [GitHub - libslirp for Linux made easy peasy](https://github.com/virtualsquare/libvdeslirp)

## Other details

I need someone to build Android libretro core for this version.

Ultimately,元旦快乐！
