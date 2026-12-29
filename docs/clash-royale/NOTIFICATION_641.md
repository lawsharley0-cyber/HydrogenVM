# Offline notification request on entering the home screen

Report #641, signature d48af60e3dca, shows NotificationManager calling MessageManager after reaching HomeScreen on 2.1306.1. The supplied log ends with outgoing 10107, outgoing 10113 and an unsupported prototype request. The guest then calls abort. This is separate from the earlier null home pointer in #636.

The local guest has no push provider. Its source now consumes 10113 after login using the usual disposal path. For the exact executable identified in the report, the loader redirects the guest builder's send trampoline in memory. It uses the guest's own type getter and two cleanup methods for 10113. All other messages continue to the original transport. The installed file, profile, training and network settings stay unchanged.

The standalone hvm_clash_tests case uses a synthetic guest trampoline. It failed before the handler was added, then passed along with the hash mismatch, training and unknown request checks. A device run on the reported version still needs to confirm the home screen, first battle and relaunch with the existing profile.
