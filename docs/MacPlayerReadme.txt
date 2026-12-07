macOS (Apple silicon) game, built with RavenEngine

Keep this folder together and open the game's executable file (the one
named after the game). The first level opens automatically. You can move
the whole folder anywhere, including a read-only location: settings, saves
and logs go to your user folder,
~/Library/Application Support/RavenEngine/<game>.

What this game needs

- A Mac with Apple silicon. The game brings its own Vulkan runtime
  (libvulkan.1.dylib and MoltenVK, which runs Vulkan on Metal), so nothing
  else needs to be installed.
- If macOS says the game cannot be opened because it is from an
  unidentified developer, the game was not signed and notarized by its
  developers. Control-click the executable, choose Open, and confirm.

If the game stops with an error

The game saves a crash report, tells you where it is and offers to show
its folder in Finder. Each report is a folder under
~/Library/Application Support/RavenEngine/<game>/Crashes holding
crash.txt (the call stacks of the game's threads) and the log of that
run. To help fix the problem, send that folder to the game's developers.
Logs of the last ten runs are in the Logs folder beside it. A crash
report names the game's files and folders on this computer, which can
include your user name.

Licenses for bundled third-party components are in Licenses/.
