Windows x64 game, built with RavenEngine

Keep this folder together and open the game's .exe file. The first level
opens automatically. You can move the whole folder anywhere, including a
read-only location: settings, saves and logs go to your user folder,
%LOCALAPPDATA%\RavenEngine\<game>.

What this game needs

- A graphics driver with Vulkan 1.2 support, which includes the Vulkan
  loader (vulkan-1.dll). Current drivers from NVIDIA, AMD and Intel do.
- The latest Microsoft Visual C++ Redistributable (x64), from Microsoft's
  download page. Most Windows machines already have it. A game whose
  folder contains vcruntime140.dll brings its own copy and does not need it.

If the game stops with an error

The game saves a crash report, tells you where it is and offers to open
its folder. Each report is a folder under
%LOCALAPPDATA%\RavenEngine\<game>\Crashes holding a crash dump and the log
of that run. To help fix the problem, send that folder to the game's
developers. Logs of the last ten runs are in the Logs folder beside
it. A crash dump holds part of the game's memory at the moment it stopped,
which can include folder names on this computer, such as your user name.

Licenses for bundled third-party components are in Licenses/.
