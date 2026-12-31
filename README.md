# Neko Project II 0.86 kai (Usermod -> User Modified Version)
Jan <F10>1, 2027<br>

## Build

- Termux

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

## Net Usage

1. default gateway(fixed) : 10.0.2.2
2. default IP(flexible): 10.0.2.15
3. default DNS(fixed): 10.0.2.3
4. default mask(fixed): 225.225.225.0

- before launching , you must set the environmental variables like:

``` bash
$ export NP2KAI_FWD="2323:23,5000:5000"
$ export NP2KAI_FWD_HOST=any
$ export NP2KAI_GUEST_IP=10.0.2.15

```

or store them in the .rc file for your shell

this way , you can use the Ethernet without a TAP device.

## Other details

I need someone to build Android libretro core for this version.

Ultimately,元旦快乐！
