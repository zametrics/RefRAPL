{ pkgs ? import (fetchTarball "https://github.com/NixOS/nixpkgs/archive/ac62194c3917d5f474c1a844b6fd6da2db95077d.tar.gz") {} }:

pkgs.stdenv.mkDerivation rec {
  pname = "rapl_ref_mod";
  version = "0.1";

  src = ./src;

  # Use kernel headers from nixpkgs
  nativeBuildInputs = pkgs.linuxPackages_latest.kernel.moduleBuildDependencies;

  makeFlags = [
    "KERNEL_SRC=${pkgs.linuxPackages_latest.kernel.dev}/lib/modules/${pkgs.linuxPackages_latest.kernel.modDirVersion}/build"
  ];

  installPhase = ''
    mkdir -p $out/lib/modules/${pkgs.linuxPackages_latest.kernel.modDirVersion}/extra
    cp rapl_ref_mod.ko $out/lib/modules/${pkgs.linuxPackages_latest.kernel.modDirVersion}/extra/
  '';

  meta = {
    description = "RAPL Measurement Ref Kernel Module";
    license = pkgs.lib.licenses.gpl2;
  };
}
