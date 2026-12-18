{ pkgs ? import <nixpkgs> {} }:
let sdk = pkgs.pico-sdk.override { withSubmodules = true; };
in pkgs.mkShell {
  packages = with pkgs; [ cmake ninja gcc-arm-embedded picotool patch python3 nodejs qrencode wireguard-tools iproute2 util-linux ];
  PICO_SDK_PATH = "${sdk}/lib/pico-sdk";
  picotool_DIR = "${pkgs.picotool}/lib/cmake/picotool";
}
