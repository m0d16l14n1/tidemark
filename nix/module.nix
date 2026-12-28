{ config, lib, pkgs, ... }:

let
  cfg = config.services.tidemark;
in
{
  options.services.tidemark = {
    enable = lib.mkEnableOption "tidemark, the battery charge limit shared between macOS and Linux";
    package = lib.mkOption {
      type = lib.types.package;
      default = pkgs.callPackage ./package.nix { };
      description = "The tidemark package.";
    };
    battery = lib.mkOption {
      type = lib.types.str;
      default = "macsmc-battery";
      description = "Name of the battery under /sys/class/power_supply.";
    };
    esp = lib.mkOption {
      type = lib.types.nullOr lib.types.str;
      default = null;
      example = "/boot";
      description = "Mount point of the EFI system partition that holds the shared record. null = automatic.";
    };
  };

  config = lib.mkIf cfg.enable {
    environment.systemPackages = [ cfg.package ];
    environment.etc."tidemark.conf".text = ''
      # Managed by NixOS (services.tidemark)
      ESP=${if cfg.esp == null then "" else cfg.esp}
    '';

    systemd.services.tidemark = {
      description = "tidemark: apply the battery charge limit shared with macOS and Windows";
      after = [ "local-fs.target" "systemd-udevd.service" ];
      wantedBy = [ "multi-user.target" ];
      serviceConfig = {
        Type = "oneshot";
        RemainAfterExit = true;
        ExecStart = "${cfg.package}/bin/tidemark boot";
        ExecStop = "${cfg.package}/bin/tidemark save";
        TimeoutStartSec = 90;
      };
    };

    systemd.services.tidemark-save = {
      description = "tidemark: save the battery charge limit and share it with the other systems";
      after = [ "tidemark.service" ];
      serviceConfig = {
        Type = "oneshot";
        ExecStart = "${cfg.package}/bin/tidemark save";
      };
    };

    systemd.paths.tidemark-watch = {
      description = "tidemark: watch the battery charge limit for changes";
      wantedBy = [ "multi-user.target" ];
      pathConfig = {
        PathChanged = "/sys/class/power_supply/${cfg.battery}/charge_control_end_threshold";
        Unit = "tidemark-save.service";
      };
    };
  };
}
