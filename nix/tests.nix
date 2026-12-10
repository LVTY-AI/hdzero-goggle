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
    # Run every suite so one failure doesn't hide the others.
    failed=()
    for makefile in test/*/Makefile; do
      echo "== ''${makefile%/Makefile}"
      make -C "''${makefile%/Makefile}" run || failed+=("''${makefile%/Makefile}")
    done
    for script in test/safety/*.py; do
      echo "== $script"
      python3 "$script" || failed+=("$script")
    done
    if (( ''${#failed[@]} )); then
      printf 'FAILED: %s\n' "''${failed[@]}"
      exit 1
    fi
    touch $out
    runHook postBuild
  '';
}
