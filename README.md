# PropCoexist

Install as many poster, magazine and vending machine replacer mods as you like, and every one of them shows up in the game, even if they replace the same poster or machine.

Normally, when two mods replace the same poster, you only see the one that wins the load order. PropCoexist adds the
pictures of the other replacers to [Infinite Randomizer Framework](https://www.nexusmods.com/cyberpunk2077/mods/24360)
(IRF) as extra choices, so IRF picks one of them for each poster, magazine and vending machine in the city.

- Shows every installed replacer in the game, not only the one that wins the load order
- Keeps the shape of each vending machine: a machine only gets pictures made for machines of the same shape
- Can also keep the vanilla versions of the replaced pictures in the mix (off by default)
- Lets you choose, per mod, how often its pictures appear, in a window in the Cyber Engine Tweaks overlay
- Doesn't modify game files or mod files. It only adds its own files, and removes its pools from IRF's folder when you
  quit the game

## Supported props

PropCoexist covers the props listed in IRF's categories:

- Posters (65 with IRF 1.1.2)
- Magazines (14 with IRF 1.1.2)
- Vending machines (the 9 machine types in IRF's categories)

Weapon vending machines and other machines that IRF's categories don't list are not covered. They show the pictures
of the mod that wins the load order. Support for holograms is planned.

## Upgrading from 1.0.0

By default, PropCoexist no longer shows the vanilla versions of the pictures that your mods replace. The mod that wins
the load order shows in their place, and the other mods are added as before. To get the 1.0.0 behavior back, check
**Show vanilla versions of replaced pictures** in the PropCoexist window and restart the game.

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
4. Install your poster, magazine and vending machine replacers as usual

### Settings

The settings are in the Cyber Engine Tweaks overlay. If you haven't used Cyber Engine Tweaks before, it asks you to
choose a key for the overlay the first time you start the game. You can change the key later in the Settings tab of the
overlay.

Open the overlay and find the window titled **PropCoexist** (IRF's own window is titled **Infinite Randomizer
Framework**). It lists the mods that PropCoexist found.

- **Show vanilla versions of replaced pictures**: Off by default. When it's off, the mod that wins the load order keeps
  the places of the pictures it replaces, and the vanilla versions of those pictures don't show. When it's on, the
  vanilla versions are put back and show next to the mods' pictures. Vanilla pictures that no mod replaces show either
  way. The change applies on the next game start.
- **Convert**: Uncheck it to use a mod as a normal replacer again. Its pictures then show in place of the vanilla
  pictures, as they do without PropCoexist. The change applies on the next game start.
- **Weight**: How often the mod's pictures appear. Every vanilla picture has a weight of 1, and so does every picture of
  a mod by default. A mod that replaces only a few posters shows up rarely, so raise its weight to see it more often.
  The change applies to the areas that load after it. Weights go from 0.1 to 100. To allow higher values, edit the
  `max-weight` line in `bin\x64\plugins\cyber_engine_tweaks\mods\PropCoexist\settings.tsv` while the game isn't running.

To hide the vanilla pictures, or the pictures of one mod, turn off its pool in IRF's window. The vanilla pools are
named `Vanilla-<category>`, such as `Vanilla-PostersVertical` or `Vanilla-VendingMachine-A`, and the pools of
PropCoexist are named `PropCoexist-<id>-<mod name>-<category>`. The mods' pictures keep showing when you turn off the
vanilla pools.

If no pool is left on for a type of vending machine, the machines of that type would show the pictures of other types.
When PropCoexist converts vending machine replacers, it prevents that: it adds the vanilla machines of that type, on
game start and when you close the overlay, and lists those types in its window.

### How it works

On every game start, PropCoexist reads IRF's categories and checks your mods for files that change their pictures. For
each of these mods, it copies the mod's files to new paths and adds the copies to IRF as a pool. For vending machines,
it also copies the machine files that use the mod's pictures. IRF then picks a version for each poster and machine
every time an area loads. With **Show vanilla versions of replaced pictures** on, PropCoexist also puts the vanilla
files back at the original paths.

The generated files are stored in `r6\cache\PropCoexist`. The pools are written to IRF's `data\variantPools` folder on
every game start and removed when you quit the game. Mods that keep the vanilla pictures and only change other
textures, such as normal maps, are not converted and work as they do without PropCoexist.

## Notes

- With **Show vanilla versions of replaced pictures** off, the pictures of the mod that wins the load order come from
  IRF's vanilla pools and keep a weight of 1, unless you turn those pools off.
- With **Show vanilla versions of replaced pictures** on, mods that only make the vanilla pictures sharper show up next
  to the vanilla ones. If you want them to replace the vanilla pictures instead, uncheck Convert for them.
- With **Show vanilla versions of replaced pictures** on, if a mod changes a picture that other objects outside IRF's
  categories also use, those objects show the vanilla picture.
- On vending machines, only the pictures on the machine body are converted. The ads on the screens, and machines seen
  from far away, show the mod that wins the load order.
- Replacers that use ArchiveXL resource links, patches or extra archives are not converted.
- MO2 and REDmod replacers haven't been tested.

### Uninstalling

PropCoexist removes its pools from IRF's folder when you quit the game normally. After that, remove
`red4ext\plugins\PropCoexist` and `bin\x64\plugins\cyber_engine_tweaks\mods\PropCoexist`.

If the game crashed or was closed by force the last time, also delete the `PropCoexist-*.json` files in
`bin\x64\plugins\cyber_engine_tweaks\mods\InfiniteRandomizerFramework\data\variantPools`. If you leave these files,
they still show up in the list of IRF's window, and IRF writes errors to its log because the files they point to are
gone. You can also delete `r6\cache\PropCoexist`, but don't delete the whole `r6\cache` directory, since it contains
game files.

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
