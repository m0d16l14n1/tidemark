{
  description = "tidemark: one battery charge limit for macOS, Linux and Windows on Apple silicon Macs";

  inputs.nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";

  outputs = { self, nixpkgs }:
    let
      forAll = f: nixpkgs.lib.genAttrs [ "aarch64-linux" ] (system: f nixpkgs.legacyPackages.${system});
    in
    {
      packages = forAll (pkgs: rec {
        tidemark = pkgs.callPackage ./nix/package.nix { };
        default = tidemark;
      });
      nixosModules.default = import ./nix/module.nix;
      nixosModules.tidemark = self.nixosModules.default;
    };
}
