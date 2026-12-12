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
    bash test/run.sh
    touch $out
    runHook postBuild
  '';
}
