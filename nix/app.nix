{
  # nixpkgs inputs
  cmake,
  lib,
  mtdutils,
  rsync,
  stdenv,

  # defined by this project
  hdzero-goggle-src,
  toolchain,

  # one of: goggle, goggle2, boxpro
  target,
}:
let
  inherit (lib)
    readFile
    removeSuffix
    toUpper
    ;
  version = removeSuffix "\n" (readFile (hdzero-goggle-src + "/VERSION"));
in
stdenv.mkDerivation {
  pname = "hdzero-${target}";
  version = version;
  src = hdzero-goggle-src;
  postPatch = ''
    substituteInPlace ./mkapp/mkapp_ota.sh \
      --replace-fail "APP_VERSION=\$(get_app_version)" "APP_VERSION=${version}"
    patchShebangs --build ./mkapp/mkapp_ota.sh
  '';
  dontConfigure = true;
  dontInstall = true;
  dontFixup = true;
  nativeBuildInputs = [
    cmake
    mtdutils
    rsync
  ];
  buildPhase = ''
    mkdir build_${target}
    cmake . -DHDZ_${toUpper target}=ON -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=${toolchain}/share/buildroot/toolchainfile.cmake -Bbuild_${target}
    cd build_${target}
    make all -j$NIX_BUILD_CORES
    mv out $out
  '';
}
