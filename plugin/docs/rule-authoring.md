# Writing rules

Rule files live in `Data/SKSE/Plugins/DICK/Effects/*.json`. Files load alphabetically (case-insensitive); files whose
name starts with `_` are skipped. Comments (`//`, `/* */`) are allowed. Point your editor at `schema/dick-effect-rules.schema.json`
for validation and completion.

```json
{
  "$schema": "../../../../plugin/schema/dick-effect-rules.schema.json",
  "version": 1,
  "rules": [
    { "id": "my.rule", "priority": 0, "match": { ... }, "assign": { ... } }
  ]
}
```

## Choosing the winner

Among rules that match a row, the highest `priority` wins; on a tie the later rule wins (later file, or later in the file).
The winning rule's whole `assign` block is used; blocks from several rules are **not** merged.

## Finding the values

Turn on "Dump active effects when the Magic menu opens" on the Active Effects page of the DICK MCM menu (or bind the dump hotkey there), open the Magic menu, then read
`Documents/My Games/Skyrim Special Edition/SKSE/DICK.log`. Each effect shows its effect form, source form,
source name and kind, keywords and caster, in the format you paste into rules.

## Forms

`"Plugin.esp|0xLOCALID"`: the plugin that **first defines** the record, plus the id without the load-order byte. For light
plugins use the 3-digit local id. Plugin names are case-insensitive. A record overridden by another plugin is still matched by
its original definition.

## Match keys

| Key | Meaning |
|---|---|
| `plugin` | Plugin that defines the source form |
| `effect.form` / `edid` / `plugin` | The magic effect (MGEF). `edid` is only filled for records that expose an editor ID at runtime, which most do not; prefer `form` |
| `effect.keywords` (all) / `keywordsAny` | Keyword editor IDs on the MGEF |
| `effect.archetype`, `effect.actorValue`, `effect.detrimental` | Archetype name (`ValueModifier`, ...), actor value name, detrimental flag |
| `source.form` / `edid` / `plugin` | The spell, enchantment, potion, ingredient or scroll that produced the effect |
| `source.kind` | `spell enchantment potion ingredient ability power lesserPower disease scroll staff unknown` (string or list) |
| `source.name` | String (exact) or `{ "exact" / "contains" / "regex" }`, all case-insensitive. Regex is compiled once at load; keep it simple |
| `source.keywords`, `source.spellType` | Keywords on the source; spell type name |
| `source.racial` | `true` when the source is on the player's race ability list |
| `caster` | `"player"`, `"follower"`, `"other"`, or `{ "form": "..." }` |
| `worn` | `{ "form", "keywords" }` of the item recorded in `ActiveEffect::source`. The worn item behind a gear effect; see `hook-research.md` |
| `anyOf`, `allOf` (lists), `not` | Combine match objects; nesting limited to 8 levels |

A `match` with no usable keys is rejected so a typo cannot create a rule that hits every row.

## Assign keys

| Key | Effect on the Active Effects row |
|---|---|
| `iconLabel` | Sets the row's `iconLabel`, which icon mods such as PNGII map to an icon |
| `iconSource` | Sets the row's `iconSource` |
| `sourceText` | Replaces the text in the Source column |
| `typeText` | Replaces the text in the Type column (otherwise DICK works the type out from the source, see below) |
| `nameText` | Replaces the effect name |
| `iconFromWorn` | Row takes the icon of the worn item that carries the effect (see below) |
| `iconLabelOnly` | With `iconLabel`: the row no longer matches the icon pack's rules for its effect form, so the label icon decides |
| `iconFromSource` | Row takes the icon of the spell, ability or other source that produced the effect |
| `iconAsForm` | Row takes the icon of an explicit form, `"Plugin.esp\|0xLOCALID"` |

`extraText`, `sortGroup`, `color` and `hide` are parsed and validated but are **not applied yet**.

When a row borrows another form's icon, DICK also copies that form's type and keywords onto the row ("Copy type and keywords" in the MCM, `iconMimicType` in the old DAEDRA.ini;
the Active Effects page). For armor it also reuses the item's own icon label. Those labels are learned from the Inventory menu whenever you
open it, and cached in `Data/SKSE/Plugins/DICK/cache/` so they are available the next time you open Active Effects.

## Errors

Every problem is logged with file name, rule index and rule id, for example
`DICK.json: rule 3 [dick.mara].match.effect.form: bad form 'x', expected "Plugin.esp|0xHEX"`. A bad rule is skipped; the
others keep working. Set `strict = true` to also reject rules containing unknown keys.

## Cookbook (placeholders, replace the forms with ones from your log)

Same effect, different source:

```json
{ "id": "xp.akatosh", "match": { "effect": { "form": "Skyrim.esm|0x0XXXXX" }, "source": { "name": "Blessing of Akatosh" } },
  "assign": { "iconLabel": "deity_akatosh" } },
{ "id": "xp.enchant", "match": { "effect": { "form": "Skyrim.esm|0x0XXXXX" }, "source": { "kind": "enchantment" } },
  "assign": { "iconLabel": "skill_experience" } }
```

Any disease the player carries, from any mod:

```json
{ "id": "any.disease", "match": { "source": { "kind": "disease" } }, "assign": { "iconLabel": "vamp_disease" } }
```

Follower-cast buffs:

```json
{ "id": "follower.buff", "match": { "caster": "follower", "effect": { "detrimental": false } }, "assign": { "extraText": "From follower" } }
```

## Registering rules from another plugin

Not available: the public API of the old standalone DAEDRA plugin was removed when it was merged into DICK. Put rule files in `Data/SKSE/Plugins/DICK/Effects/`.

## `iconFromWorn`: effects that come from gear

`"assign": { "iconFromWorn": true }` points the Active Effects row at the worn item that carries the effect (`ActiveEffect::source`),
so any icon rule that applies to that item in PNGII (form, keywords, DICK's per-item icons) applies to the effect row too. The
effect form stays available as `dickFormId` on the row. A low-priority catch-all gives every gear effect its item's icon:

```json
{ "id": "any.gear", "priority": -10, "match": { "worn": {} }, "assign": { "iconFromWorn": true } }
```

Specific rules still win over it (the winning rule's whole `assign` is used, so repeat `iconFromWorn` in them if you want both).
Needs an icon mod such as PNGII (with DICK's rules) to draw the icons. DICK reapplies a few times just after the menu opens,
because SkyUI and PNGII rebuild the rows then.

## The Type column

The Active Effects **Type** column is filled in by DICK itself, from the facts of each effect's source, so it works in any load order without rules:

1. Worn gear: `Enchantment` (or `Gear` for an ability such as a set bonus).
2. Items: `Potion`, `Poison`, `Food`, `Ingredient`, `Scroll`, `Staff`; `Disease`, `Addiction`.
3. `Shout` and `Power`.
4. Spells somebody else cast on you: `Cast by other`.
5. Abilities and spells you have: `Skill Perk` (granted by one of your perks that sits in a skill tree), `Unique Perk` (granted by any other perk of yours), `Racial` (listed in your race's spells).
6. The label list below, then `Spell` or `Ability`.

The label list (Faith for Wintersun, Blessing for names starting "Blessing of", Standing Stone, Curse, Creation Club) can be extended with `Data/SKSE/Plugins/DICK/effect-types.json`. Your entries are tried first; all conditions in an entry must match; text is not case-sensitive:

```json
{
  "types": [
    { "type": "Faith", "plugin": ["sacrosanct"] },
    { "type": "Standing Stone", "nameRegex": "^the .+ stone$" },
    { "type": "Quest reward", "pluginRegex": "^myquestmod", "nameContains": ["reward"] }
  ]
}
```

Keys: `type` (the label), `plugin` (file name contains any), `pluginRegex`, `nameStarts` (source name starts with any), `nameContains` (any), `nameRegex`. To label one specific effect, a normal rule can also set `typeText`. Reload with the reload hotkey or "Reload rules now".
