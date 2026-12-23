inputs: pkgs:
let
  flake = inputs.self.packages.${pkgs.stdenv.hostPlatform.system};

  mkTest =
    {
      name,
      hyprland,
      extraVariables ? { },
      extraTestScript ? "",
      # minutes, per hyprtester run. 15 is the test driver's default
      testerTimeout ? 15,
    }:
    pkgs.testers.runNixOSTest {
      inherit name;

      nodes.machine =
        { pkgs, ... }:
        {
          environment.systemPackages = with pkgs; [
            # Programs needed for tests
            jq
            kitty
            wl-clipboard
            xeyes
          ];

          # Enabled by default for some reason
          services.speechd.enable = false;

          environment.variables = {
            "AQ_TRACE" = "1";
            "HYPRLAND_TRACE" = "1";
            "XDG_RUNTIME_DIR" = "/tmp";
            "XDG_CACHE_HOME" = "/tmp";
            "KITTY_CONFIG_DIRECTORY" = "/etc/kitty";
          }
          // extraVariables;

          environment.etc."kitty/kitty.conf".text = ''
            confirm_os_window_close 0
            remember_window_size no
            initial_window_width  640
            initial_window_height 400
          '';

          programs.hyprland = {
            enable = true;
            package = hyprland;
            # We don't need portals in this test, so we don't set portalPackage
          };

          # Test configuration
          environment.etc."test.lua".source = "${hyprland}/share/hypr/test.lua";

          # Disable portals
          xdg.portal.enable = pkgs.lib.mkForce false;

          # Autologin root into tty
          services.getty.autologinUser = "alice";

          system.stateVersion = "24.11";

          users.users.alice = {
            isNormalUser = true;
          };

          virtualisation = {
            cores = 4;
            # Might crash with less
            memorySize = 8192;
            resolution = {
              x = 1920;
              y = 1080;
            };

            # Doesn't seem to do much, thought it would fix XWayland crashing
            qemu.options = [ "-vga none -device virtio-gpu-pci" ];
          };
        };

      testScript = ''
        # Wait for tty to be up
        machine.wait_for_unit("multi-user.target")


        # Run gtests
        print("Running gtests")
        exit_status, _out = machine.execute("su - alice -c 'hyprland_gtests 2>&1 | tee /tmp/gtestslog; exit ''${PIPESTATUS[0]}'")
        machine.execute(f'echo {exit_status} > /tmp/exit_status_gtests')

        print("Running hyprpm gtests")
        exit_status, _out = machine.execute("su - alice -c 'hyprpm_gtests 2>&1 | tee /tmp/hyprpmgtestslog; exit ''${PIPESTATUS[0]}'")
        machine.execute(f'echo {exit_status} > /tmp/exit_status_hyprpm_gtests')

        # Print logs for visibility in CI
        _, out = machine.execute("cat /tmp/gtestslog")
        print(f"gtests log:\n{out}")
        _, out = machine.execute("cat /tmp/hyprpmgtestslog")
        print(f"hyprpm gtests log:\n{out}")

        # Make sure the shipped example config parses
        print("Verifying example config")
        exit_status, _out = machine.execute("su - alice -c '${hyprland}/bin/Hyprland --verify-config -c ${hyprland}/share/hypr/hyprland.lua 2>&1 | tee /tmp/verifylog; exit ''${PIPESTATUS[0]}'")
        machine.execute(f'echo {exit_status} > /tmp/exit_status_verify')

        _, out = machine.execute("cat /tmp/verifylog")
        print(f"Example config verify log:\n{out}")

        # Run hyprtester testing framework/suite
        print("Running hyprtester")
        exit_status, _out = machine.execute("su - alice -c 'hyprtester -b ${hyprland}/bin/Hyprland -c /etc/test.lua -p ${hyprland}/lib/hyprtestplugin.so 2>&1 | tee /tmp/testerlog; exit ''${PIPESTATUS[0]}'", timeout=${toString (testerTimeout * 60)})
        print(f"Hyprtester exited with {exit_status}")

        # Print logs for visibility in CI
        _, out = machine.execute("cat /tmp/testerlog")
        print(f"Hyprtester log:\n{out}")

        # Copy logs to host
        machine.execute('cp "$(find /tmp/hypr -name *.log | head -1)" /tmp/hyprlog')
        machine.execute(f'echo {exit_status} > /tmp/exit_status')
        machine.copy_from_machine("/tmp/gtestslog")
        machine.copy_from_machine("/tmp/testerlog")
        machine.copy_from_machine("/tmp/hyprlog")
        machine.copy_from_machine("/tmp/exit_status")
        machine.copy_from_machine("/tmp/exit_status_gtests")
        machine.copy_from_machine("/tmp/hyprpmgtestslog")
        machine.copy_from_machine("/tmp/exit_status_hyprpm_gtests")
        machine.copy_from_machine("/tmp/verifylog")
        machine.copy_from_machine("/tmp/exit_status_verify")

        # Run the shipping smoke tests against the example config. After copying the main log, as this starts a second instance.
        print("Running hyprtester (shipping)")
        exit_status, _out = machine.execute("su - alice -c 'hyprtester -b ${hyprland}/bin/Hyprland -c ${hyprland}/share/hypr/test-shipping.lua -p ${hyprland}/lib/hyprtestplugin.so shipping 2>&1 | tee /tmp/shippinglog; exit ''${PIPESTATUS[0]}'", timeout=${toString (testerTimeout * 60)})
        print(f"Hyprtester (shipping) exited with {exit_status}")
        machine.execute(f'echo {exit_status} > /tmp/exit_status_shipping')

        _, out = machine.execute("cat /tmp/shippinglog")
        print(f"Hyprtester (shipping) log:\n{out}")

        machine.copy_from_machine("/tmp/shippinglog")
        machine.copy_from_machine("/tmp/exit_status_shipping")

        ${extraTestScript}

        # Finally - shutdown
        machine.shutdown()
      '';
    };
in
{
  tests = mkTest {
    name = "hyprland-tests";
    hyprland = flake.hyprland-with-tests;
  };

  tests-asan = mkTest {
    name = "hyprland-tests-asan";
    hyprland = pkgs.hyprland-with-tests-asan;
    testerTimeout = 45;

    extraVariables = {
      "ASAN_OPTIONS" = "detect_odr_violation=0:detect_leaks=0:log_path=/tmp/asan";
      "HYPRLAND_NO_CRASHREPORTER" = "1";
    };

    extraTestScript = ''
      # Collect ASan reports from every instrumented process
      machine.execute("cat /tmp/asan.* > /tmp/asanlog 2>/dev/null; true")
      exit_status, _out = machine.execute("[ ! -s /tmp/asanlog ]")
      machine.execute(f'echo {exit_status} > /tmp/exit_status_asan')

      _, out = machine.execute("cat /tmp/asanlog")
      print(f"ASan log:\n{out}")

      machine.copy_from_machine("/tmp/asanlog")
      machine.copy_from_machine("/tmp/exit_status_asan")
    '';
  };
}
