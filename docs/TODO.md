# Roadmap & TODO

## Techs & Goods
- **Soil fertility replenishment tech:** Add progressive agricultural technologies (e.g., three-field / Norfolk four-course crop rotation, legumes/clover nitrogen fixation, livestock manure management, synthetic fertilizer / Haber-Bosch) that prevent or actively replenish soil fertility depletion under intensive commercial farming.
- **Real multi-tier tech tree & expanded goods list:** Replace the dummy productivity tech with real unlockable technologies tied to new goods (tools, cloth, pottery, iron, etc.) so displaced farm labor flows into diverse, non-saturated sectors.
- **Porcelain dedicated mineral inputs (future phase):** Upgrade `porcelain` from its current rare kaolin terrain deposit + `2 wood` kiln fuel recipe to require dedicated mined mineral resources (`kaolin` / `petuntse` clay) and `coal` high-temperature kiln fuel, enabling kaolin ore trade and industrial porcelain kilns.
- **Transportation tech & propaganda mobility hooks:** Wire unlocked transport technologies (turnpikes, canals, railroads, automobiles) and government propaganda decrees into `Nation.transport_mobility_mod` and `Nation.propaganda_occupation_mod` to dynamically shift youth parental-occupation stickiness.

## Economy & Demography (In Progress)
- Anti-monopoly & land-reform government policies (progressive land tax, antitrust/breakup decrees, tenant protections) to counter capitalist land/wealth concentration organically instead of hardcoded area caps.
- Frontier settlement arable plots & starter farms on newly settled wilderness tiles (fixes `c68`-style `plots=[]` food traps).
- Farmer land-attachment & eldest-child farm-heir retention (breaking-even farmers stay on their land; firstborn child stays to keep the family farm going while younger siblings can enter crafts/trade).
- Uncapped farm consolidation (no hardcoded `MAX_CONSOLIDATED_AREA` cap) + bank credit for land acquisition.
- Dead-agent estate cash transfer (inherit to heirs or escheat to `gov.agent` so base money isn't stranded in dead wallets).
