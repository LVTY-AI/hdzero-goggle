{
  # nixpkgs inputs
  python3,
  stdenv,

  # defined by this project
  hdzero-goggle-src,
}:
stdenv.mkDerivation {
  name = "hdzero-host-tests";
  src = hdzero-goggle-src;
  nativeBuildInputs = [ python3 ];
  dontConfigure = true;
  dontInstall = true;
  dontFixup = true;
  buildPhase = ''
    runHook preBuild
    for makefile in test/*/Makefile; do
      echo "== ''${makefile%/Makefile}"
      make -C "''${makefile%/Makefile}" run
    done
    for script in test/safety/*.py; do
      echo "== $script"
      python3 "$script"
    done
    touch $out
    runHook postBuild
  '';
}
