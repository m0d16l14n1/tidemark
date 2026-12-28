{ lib, stdenvNoCC, makeWrapper, coreutils, util-linux, gnused, systemd }:

stdenvNoCC.mkDerivation {
  pname = "tidemark";
  version = "1.1.0";
  src = lib.cleanSource ../.;
  nativeBuildInputs = [ makeWrapper ];
  dontBuild = true;
  installPhase = ''
    runHook preInstall
    install -Dm755 linux/tidemark $out/bin/tidemark
    wrapProgram $out/bin/tidemark --prefix PATH : ${lib.makeBinPath [ coreutils util-linux gnused systemd ]}
    runHook postInstall
  '';
  meta = {
    description = "One battery charge limit for macOS, Linux and Windows on Apple silicon Macs";
    homepage = "https://github.com/m0d16l14n1/tidemark";
    license = lib.licenses.gpl2Plus;
    platforms = [ "aarch64-linux" ];
    mainProgram = "tidemark";
  };
}
