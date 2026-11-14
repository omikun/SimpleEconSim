/* Nutrition and unrest: observations, source reasons, and realized events. */
(() => {
  const C=window.EconomicCharts,D=window.EconomicDistribution,{esc,fmt,label,stat,table,cells}=C;
  const trends=(run,s)=>window.EconomicViews.windowRows(run,s);
  function reasonRows(people){
    const counts=new Map();let unknown=0;
    for(const person of people){
      const reasons=new Set(person.evidence.filter(e=>e.kind==='food_purchase_result'&&e.inputs.unfilled>0).map(e=>e.inputs.reason));
      if(!reasons.size)unknown++;
      for(const reason of reasons)counts.set(reason,(counts.get(reason)||0)+1);
    }
    return [...counts].sort((a,b)=>b[1]-a[1]).concat([['No recorded failed purchase',unknown]]);
  }
  function hunger(root,run,s,data,change){
    const all=data.people,underfed=all.filter(p=>p.nutrition.deficit>0);
    const low=p=>p.nutrition.reserve<p.nutrition.initial_reserve/4;
    const reasons=reasonRows(underfed);
    if(!reasons.some(([r])=>r===s.hungerReason))s.hungerReason='all';
    const reason=s.hungerReason||'all';
    const matchesReason=p=>{const failed=p.evidence.filter(e=>e.kind==='food_purchase_result'&&e.inputs.unfilled>0);return reason==='all'||(reason==='No recorded failed purchase'?!failed.length:failed.some(e=>e.inputs.reason===reason));};
    const people=all.filter(p=>(s.hungerFilter==='all'||(s.hungerFilter==='low'?low(p):p.nutrition.deficit>0))&&matchesReason(p))
      .sort((a,b)=>b.nutrition.deficit-a.nutrition.deficit||a.nutrition.reserve-b.nutrition.reserve);
    const classes=[...new Set(all.map(p=>p.social_class))].sort();
    if(!people.some(p=>p.id===+s.person))s.person=people[0]?.id||null;
    root.innerHTML=`<h2>Hunger: who misses meals, and what happened</h2><p class="inline-help">A calorie deficit is unmet energy need this turn. Body reserves measure accumulated depletion. Food held at the end of a turn does not prove it was available at meal time.</p>
      <div class="stats">${stat('Underfed',fmt(underfed.length,0)+' / '+fmt(all.length,0),fmt(underfed.length/Math.max(1,all.length)*100)+'% of living residents')}${stat('Calorie gap',fmt(underfed.reduce((v,p)=>v+p.nutrition.deficit,0),0),'kcal this turn')}${stat('Low body reserves',fmt(all.filter(low).length,0),'below 25% of initial reserves')}${stat('Empty body reserves',fmt(all.filter(p=>p.nutrition.reserve<=0).length,0))}</div>
      <div id="hunger-key" class="key"></div><div id="hunger-trend" class="chart"></div>
      <div class="split"><section><h3>Observed purchase failures among underfed residents</h3>${table(['Recorded reason','People'],reasons.map(([r,n])=>cells([`<button class="link" data-hunger-reason="${esc(r)}">${esc(label(r))}</button>`,fmt(n,0)])))}<p class="table-note">Select a reason to inspect the affected people. A person may have more than one failed order. These are source-recorded access failures, not a causal partition of hunger. No failed purchase can also mean no bid, a dependent relying on sharing, or incomplete evidence.</p></section><section><h3>Food access by tile</h3>${table(['Tile','Underfed','Residents','Commons access','Food quote'],data.politics.map(t=>{const p=all.filter(p=>p.tile===t.tile);return cells([esc(t.tile),fmt(p.filter(p=>p.nutrition.deficit>0).length,0),fmt(p.length,0),fmt(t.commons_access*100)+'%',fmt(t.food_quote,3)]);} ))}<p class="table-note">Commons access and quoted food prices are context, not proof of an individual cause. Inspect meal-time cash and actual market failures below.</p></section></div>
      <h3>Hunger and household finances by class</h3>${table(['Class','Residents','Underfed','Underfed share','Mean money','Mean debt'],classes.map(c=>{const p=all.filter(p=>p.social_class===c),hungry=p.filter(p=>p.nutrition.deficit>0).length;return cells([esc(label(c)),fmt(p.length,0),fmt(hungry,0),fmt(hungry/p.length*100)+'%',fmt(p.reduce((n,p)=>n+(D.account(p,s).liquid||0),0)/p.length),fmt(p.reduce((n,p)=>n+(D.account(p,s).debt||0),0)/p.length)]);}))}<p class="table-note">Closing financial averages are in ${esc(s.currency)}. Class associations do not by themselves establish a cause.</p>
      <div class="subcontrols"><label>People shown<select id="hunger-filter"><option value="underfed">Underfed this turn</option><option value="low" ${s.hungerFilter==='low'?'selected':''}>Low body reserves</option><option value="all" ${s.hungerFilter==='all'?'selected':''}>All residents</option></select></label><label>Recorded access result<select id="hunger-reason"><option value="all">All access results</option>${reasons.map(([r])=>`<option value="${esc(r)}" ${r===reason?'selected':''}>${esc(label(r))}</option>`).join('')}</select></label></div>
      <div class="split"><section><h3>People and nutrition</h3><div class="rank-table">${table(['Person','Deficit kcal','Eaten kcal','Reserves kcal','Closing food'],people.map(p=>cells([D.personButton(p),fmt(p.nutrition.deficit,0),fmt(p.nutrition.eaten,0),fmt(p.nutrition.reserve,0),fmt(p.nutrition.food,2)])))}</div></section><section><div id="hunger-person"></div><div id="hunger-evidence"></div></section></div>
      <details><summary>People who died or left national scope (${data.departed.length})</summary><p>Kept separate from the living-resident rates above. Evidence records the person's state during this turn, before death or departure.</p>${data.departed.map(p=>`<h3>Person #${p.id}</h3>${D.evidence(p.evidence)}`).join('')}</details>`;
    const series=[{name:'Underfed residents (%)',points:trends(run,s).map(r=>{const h=r.snapshot.society.hunger;return {x:r.turn,y:h.underfed/Math.max(1,h.people)*100};})},
      {name:'Low-reserve residents (%)',points:trends(run,s).map(r=>{const h=r.snapshot.society.hunger;return {x:r.turn,y:h.low_reserve/Math.max(1,h.people)*100};})}];
    C.legend(root.querySelector('#hunger-key'),series);C.line(root.querySelector('#hunger-trend'),series,{unit:'% of living residents',selected:s.turn,onSelect:turn=>change({turn})});
    root.querySelector('#hunger-filter').onchange=e=>change({hungerFilter:e.target.value});D.bindPeople(root,change);
    root.querySelector('#hunger-reason').onchange=e=>change({hungerReason:e.target.value});root.querySelectorAll('[data-hunger-reason]').forEach(b=>b.onclick=()=>change({hungerFilter:'underfed',hungerReason:b.dataset.hungerReason}));
    const person=people.find(p=>p.id===+s.person);D.personCard(root.querySelector('#hunger-person'),person,s,change);
    if(person){
      const intake=person.evidence.filter(e=>e.kind==='household_food_intake').at(-1),purchase=person.evidence.filter(e=>e.kind==='food_purchase_result');
      root.querySelector('#hunger-evidence').innerHTML=`<h3>At the meal and market</h3>${intake?table(['Observation','Value'],[
        ['Wanted / eaten food',fmt(intake.inputs.desired_food_units,3)+' / '+fmt(intake.inputs.eaten_food_units,3)],
        ['Effective need at meal',fmt(intake.inputs.effective_calorie_need_kcal,0)+' kcal'],
        ['Cash at meal',fmt(intake.context?.cash,2)+' '+(person.currency||'')],
        ['Deposits at meal',Object.entries(intake.context?.deposits||{}).map(([c,v])=>`${c} ${fmt(v)}`).join(', ')||'0'],
        ['Food inventory before meal',fmt(intake.inputs.household_food_inventory_before,3)],
        ['Parent food at meal',fmt(intake.context?.parent_food,3)]].map(cells)):'<p class="table-note">No detailed meal event was emitted. A steady, fully met meal can omit this event.</p>'}
        ${table(['Purchase result','Submitted','Unfilled','Cash before','Lowest ask'],purchase.map(e=>cells([esc(label(e.inputs.reason)),fmt(e.inputs.submitted),fmt(e.inputs.unfilled),fmt(e.inputs.cash_before),fmt(e.inputs.lowest_ask)])))}<p class="table-note">Later aid can change closing nutrition after the recorded meal. A blank eaten value means no ordinary meal was recorded for this person this turn.</p>`;
    }
  }
  function unrest(root,run,s,data,change){
    const tiles=data.politics;
    if(!tiles.some(t=>t.tile===s.tile))s.tile=tiles[0]?.tile||'all';
    const tile=tiles.find(t=>t.tile===s.tile);
    if(!tile){C.empty(root,'No national tiles to inspect.');return;}
    const roll=tile.evidence.filter(e=>e.kind==='unrest_roll').at(-1),intensities=roll?.inputs.intensities||tile.event.intensities||{};
    const people=data.people.filter(p=>p.tile===s.tile),sources=tile.grievances.raw||{};
    root.innerHTML=`<h2>Unrest energy and the stage actually reached</h2><p class="inline-help">Unrest is resolved per tile. Smooth escalation pressures overlap; the actual event uses a shared random draw plus legitimacy, crowd and defense gates. Energy alone does not guarantee a takeover.</p>
      <div class="subcontrols"><label>Tile<select id="unrest-tile">${tiles.map(t=>`<option ${t.tile===s.tile?'selected':''}>${esc(t.tile)}</option>`).join('')}</select></label></div>
      <div class="stats">${stat('Closing energy',fmt(tile.energy,2),'score out of 10')}${stat('Realized event',label(tile.realized_stage),'selected tile / turn')}${stat('Legitimacy',fmt(tile.legitimacy,3))}${stat('Striking / revolting',`${people.filter(p=>p.nutrition.striking).length} / ${people.filter(p=>p.nutrition.revolting).length}`,'living individuals')}</div>
      ${table(['Tile','Closing energy','Energy at roll','Realized stage'],tiles.map(t=>cells([`<button class="link" data-tile="${esc(t.tile)}">${esc(t.tile)}</button>`,fmt(t.energy,2),fmt(t.evidence.filter(e=>e.kind==='unrest_roll').at(-1)?.inputs.energy,2),`<span class="stage ${esc(t.realized_stage)}">${esc(label(t.realized_stage))}</span>`])))}
      <div id="unrest-key" class="key"></div><div id="unrest-trend" class="chart"></div>
      <div class="split"><section><h3>Source grievance scores · ${esc(tile.tile)}</h3>${table(['Source','Score'],Object.entries(sources).sort((a,b)=>b[1]-a[1]).map(([k,v])=>cells([esc(label(k)),fmt(v,3)])))}<p class="table-note">Diagnostic source scores are not a direct additive energy budget: factions weight them differently. The source update records faction additions and the capped energy formula.</p></section><section><h3>Escalation pressures at the roll</h3>${table(['Stage','Pressure'],Object.entries(intensities).map(([k,v])=>cells([esc(label(k)),fmt(v*100)+'%'])))}<p class="table-note">These overlapping pressures are cumulative draw thresholds, not mutually exclusive probabilities. Realized events remain separate. Closing energy may include later repression or other adjustments.</p>${D.evidence(tile.evidence.filter(e=>e.kind==='protest_energy_update'||e.kind==='unrest_roll'))}</section></div>
      <h3>Factions and membership</h3><p class="table-note">People can belong to several identity and class factions. Support and grievance are faction values, not counts of unique protesters.</p>${table(['Faction','Kind','Recorded members','Support','Grievance'],tile.factions.map(f=>cells([esc(f.name),esc(f.kind),fmt(f.members.length,0),fmt(f.support,3),fmt(f.grievance,3)])))}
      <h3>Who is in what state · ${esc(tile.tile)}</h3><div class="rank-table">${table(['Person','Class','Hunger deficit','Striking','In revolt','Factions'],people.sort((a,b)=>Number(b.nutrition.revolting)-Number(a.nutrition.revolting)||Number(b.nutrition.striking)-Number(a.nutrition.striking)).map(p=>cells([D.personButton(p),esc(label(p.social_class)),fmt(p.nutrition.deficit,0),p.nutrition.striking?'Yes':'No',p.nutrition.revolting?'Yes':'No',esc(tile.factions.filter(f=>f.members.includes(p.id)).map(f=>f.name).join(', '))])))}</div>
      <details><summary>Other political outcomes and conditions</summary>${D.evidence(tile.evidence.filter(e=>!['protest_energy_update','unrest_roll'].includes(e.kind)))}</details>`;
    const series=tiles.map(t=>({name:t.tile,points:trends(run,s).map(r=>({x:r.turn,y:r.snapshot.society.unrest[t.tile]?.energy??null}))}));
    C.legend(root.querySelector('#unrest-key'),series);C.line(root.querySelector('#unrest-trend'),series,{unit:'Unrest energy / 10',selected:s.turn,onSelect:turn=>change({turn})});
    root.querySelector('#unrest-tile').onchange=e=>change({tile:e.target.value});root.querySelectorAll('[data-tile]').forEach(b=>b.onclick=()=>change({tile:b.dataset.tile}));D.bindPeople(root,change,'distribution');
  }
  window.EconomicSociety={hunger,unrest};
})();
