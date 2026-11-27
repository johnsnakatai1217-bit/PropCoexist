# PropCoexist

Install as many poster and magazine replacer mods as you like, and every one of them shows up in the game, even if they replace the same poster.

Normally, when two mods replace the same poster, you only see the one that wins the load order. PropCoexist adds the
pictures of each replacer to [Infinite Randomizer Framework](https://www.nexusmods.com/cyberpunk2077/mods/24360) (IRF)
as extra choices and keeps the vanilla picture, so IRF picks one of them for each poster and magazine in the city.

- Shows every installed replacer in the game, not only the one that wins the load order
- Keeps the vanilla pictures in the mix. You can turn them off in IRF's window
- Lets you choose, per mod, how often its pictures appear, in a window in the Cyber Engine Tweaks overlay
- Doesn't modify game files or mod files. It only adds its own files, including its pools in IRF's folder

## Supported props

PropCoexist covers the props listed in IRF's categories:

- Posters (65 with IRF 1.1.2)
- Magazines (14 with IRF 1.1.2)

Support for holograms and vending machines is planned.

## Getting Started

### Requirements

- Cyberpunk 2077 2.5
- [RED4ext](https://docs.red4ext.com/getting-started/installing-red4ext) 1.31.1+
- [Cyber Engine Tweaks](https://github.com/maximegmd/CyberEngineTweaks) 1.38.1+
- [Infinite Randomizer Framework](https://github.com/notaspirit/InfiniteRandomizerFramework) 1.1.2+ and its requirements

### Installation

1. Install the requirements
2. Download PropCoexist from [Nexus Mods](https://www.nexusmods.com/cyberpunk2077/mods/39845) or [GitHub Releases](https://github.com/johnsnakatai1217-bit/PropCoexist/releases)
3. Extract the release archive `PropCoexist-x.x.x.zip` into the Cyberpunk 2077 directory, or install it with Vortex
4. Install your poster and magazine replacers as usual

### Settings

The settings are in the Cyber Engine Tweaks overlay. If you haven't used Cyber Engine Tweaks before, it asks you to
choose a key for the overlay the first time you start the game. You can change the key later in the Settings tab of the
overlay.

Open the overlay and find the window titled **PropCoexist** (IRF's own window is titled **Infinite Randomizer
Framework**). It lists the mods that PropCoexist found.

- **Convert**: Uncheck it to use a mod as a normal replacer again. Its pictures then show in place of the vanilla
  pictures, as they do without PropCoexist. The change applies on the next game start.
- **Weight**: How often the mod's pictures appear. Every vanilla picture has a weight of 1, and so does every picture of
  a mod by default. A mod that replaces only a few posters shows up rarely, so raise its weight to see it more often.
  The change applies to the areas that load after it. Weights go from 0.1 to 100. To allow higher values, edit the
  `max-weight` line in `bin\x64\plugins\cyber_engine_tweaks\mods\PropCoexist\settings.tsv` while the game isn't running.

To hide the vanilla pictures, or the pictures of one mod, turn off its pool in IRF's window. The vanilla pools are
`Vanilla-PostersVertical`, `Vanilla-PostersHorizontal`, `Vanilla-MagazinesClosed` and `Vanilla-MagazinesOpen`, and the
pools of PropCoexist are named `PropCoexist-<id>-<mod name>-<category>`.

### How it works

On every game start, PropCoexist reads IRF's poster and magazine categories and checks your mods for files that change
their pictures. For each of these mods, it copies the mod's files to new paths, puts the vanilla files back at the
original paths, and adds the copies to IRF as a pool. IRF then picks a picture for each poster every time an area loads.

The generated files are stored in `r6\cache\PropCoexist`, and the pools are written to IRF's `data\variantPools` folder.
Mods that keep the vanilla pictures and only change other textures, such as normal maps, are not converted and work as
they do without PropCoexist.

## Notes

- Mods that only make the vanilla pictures sharper are converted too, so their pictures show up next to the vanilla
  ones. If you want them to replace the vanilla pictures instead, uncheck Convert for them.
- If a mod changes a picture that other objects outside IRF's categories also use, those objects show the vanilla
  picture.
- Replacers that use ArchiveXL resource links, patches or extra archives are not converted.
- MO2 and REDmod replacers haven't been tested.

### Uninstalling

Remove `red4ext\plugins\PropCoexist` and `bin\x64\plugins\cyber_engine_tweaks\mods\PropCoexist`, then delete the
`PropCoexist-*.json` files in `bin\x64\plugins\cyber_engine_tweaks\mods\InfiniteRandomizerFramework\data\variantPools`.
If you leave these files, they still show up in the list of IRF's window, and IRF writes errors to its log because the pictures they point to are gone. They don't change anything in the game. You can also delete `r6\cache\PropCoexist`, but
don't delete the whole `r6\cache` directory, since it contains game files.

### Troubleshooting

On every game start, PropCoexist writes a short report to `red4ext\logs\propcoexist-report.txt`. The report fits in one
Nexus post and contains no folder paths, so you can paste it as is. Please include it with bug reports.

The full log is written to `red4ext\logs\propcoexist-<date>.log`.

## Building from source

Requires Visual Studio Build Tools 2026 with the C++ workload, CMake 3.23+ and Git.

```powershell
git submodule update --init --recursive
powershell -ExecutionPolicy Bypass -File tools/package.ps1
```

The script builds the plugin, runs the tests and creates `dist/PropCoexist-x.x.x.zip`.

## License

PropCoexist is licensed under the [MIT License](LICENSE).
It includes code from [RED4ext.SDK](https://github.com/wopss/RED4ext.SDK) (MIT) and
[JSON for Modern C++](https://github.com/nlohmann/json) (MIT), see [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

## Credits

- [Infinite Randomizer Framework](https://github.com/notaspirit/InfiniteRandomizerFramework) by sprt_, which places the
  pictures in the world
- [RED4ext](https://github.com/wopss/RED4ext) by WopsS
- [Cyber Engine Tweaks](https://github.com/maximegmd/CyberEngineTweaks), which shows the settings window
- [AdCoexist](https://www.nexusmods.com/cyberpunk2077/mods/39192), which does the same for billboard ads and shares
  its archive code with PropCoexist

This is an unofficial fan work and is not approved/endorsed by CD PROJEKT RED.
