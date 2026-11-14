/* Aggregate views share one selection model and preserve exact recorded units. */
(() => {
  const C=window.EconomicCharts,{esc,fmt,label,stat,table,cells}=C;
  const selected=(run,s)=>run.turns.find(t=>t.turn===s.turn)||run.turns.at(-1);
  const windowRows=(run,s)=>run.turns.filter(t=>t.turn>=s.from&&t.turn<=s.to);
  const flowRows=(run,s)=>s.aggregation==='turn'?[selected(run,s)]:windowRows(run,s);
  const sum=(rows,fn)=>rows.reduce((n,r)=>n+(+fn(r)||0),0);
  const delta=(value,base)=>base?((value/base-1)*100):null;
  function aggregate(rows,key){const map=new Map();for(const r of rows){const k=key(r);if(!map.has(k))map.set(k,{...r,value:0,count:0});const v=map.get(k);v.value+=r.value;v.count+=r.count||0;}return [...map.values()];}
  function readout(root,value){root.querySelector('.readout').textContent=value;}
  function flows(root,run,s,change,kind){
    const food=kind==='food',all=flowRows(run,s).flatMap(r=>r[kind]).filter(e=>food||e.currency===s.currency);
    const kinds=[...new Set(all.map(e=>e.kind))].sort();if(!kinds.includes(s.flowKind))s.flowKind='all';
    const current=selected(run,s);const gaps=food?current.food_bridge:current.cash_bridge.filter(r=>r.currency===s.currency);
    const gap=gaps.reduce((n,r)=>n+Math.abs(r.residual),0);
    const quality=gap>.01?`<p class="quality-gap">Unexplained / scope-change stock movements at turn ${s.turn}: ${fmt(gap,3)} ${food?'food units':esc(s.currency)} across groups. Recorded transfers do not fully reconcile these stocks; see the checks below.</p>`:'';
    root.innerHTML=`<h2>${food?'Food: production, stores and use':'Who pays whom'}</h2><p class="inline-help">${food?'Physical food units moving between stores and into consumption. Stocks and closing balances are shown separately below.':'Gross recorded cash transfers. Borrowing, deposits and repayments are financing movements; they are not company income.'}</p>
      ${quality}<div class="subcontrols"><label>Transfer type<select id="flow-kind"><option value="all">All recorded types</option>${kinds.map(k=>`<option ${s.flowKind===k?'selected':''} value="${esc(k)}">${esc(label(k))}</option>`).join('')}</select></label><label class="check"><input id="within-sector" type="checkbox" ${s.within?'checked':''}>Include within-group transfers</label></div>
      <div class="readout" aria-live="polite">Select a ribbon or transfer row. Widths scale within this selection; the list retains exact amounts.</div><div class="split"><div class="chart" id="flow-chart"></div><div><h3>Recorded transfers</h3><div class="flow-list" id="flow-list"></div></div></div><div id="flow-stocks" class="section-divider"></div>`;
    root.querySelector('#flow-kind').onchange=e=>change({flowKind:e.target.value});root.querySelector('#within-sector').onchange=e=>change({within:e.target.checked});
    const edges=aggregate(all.filter(e=>(s.flowKind==='all'||e.kind===s.flowKind)&&(s.within||e.source!==e.target)),e=>[e.source,e.target,e.kind].join('|')).sort((a,b)=>b.value-a.value);
    const unit=food?'food units':s.currency;
    const choose=e=>readout(root,`${label(e.source)} → ${label(e.target)} · ${label(e.kind)} · ${fmt(e.value,3)} ${unit} · ${fmt(e.count,0)} postings`);
    C.circle(root.querySelector('#flow-chart'),aggregate(edges,e=>e.source+'|'+e.target).map(e=>({...e,kind:s.flowKind==='all'?'all selected transfer types':s.flowKind})),{unit,onSelect:choose});
    root.querySelector('#flow-list').innerHTML=edges.length?edges.map((e,i)=>`<button data-edge="${i}"><span>${esc(label(e.source))} → ${esc(label(e.target))}<small>${esc(label(e.kind))} · ${fmt(e.count,0)} postings</small></span><span>${fmt(e.value,2)}</span></button>`).join(''):'<p class="empty">No recorded transfers.</p>';
    root.querySelectorAll('[data-edge]').forEach(b=>b.onclick=()=>{root.querySelectorAll('[data-edge]').forEach(x=>x.setAttribute('aria-pressed',String(x===b)));choose(edges[+b.dataset.edge]);});
    const turn=selected(run,s),target=root.querySelector('#flow-stocks');
    if(food){target.innerHTML=`<h3>Food held at end of turn ${s.turn}</h3>${table(['Store','Food units'],Object.entries(turn.snapshot.food).map(([k,v])=>cells([esc(label(k)),fmt(v,3)])))}<h3>Stock-flow checks</h3>${table(['Store','Opening','Net recorded transfer','Closing','Unexplained / scope change'],turn.food_bridge.map(r=>cells([esc(r.store),fmt(r.opening),fmt(r.net_posted),fmt(r.closing),fmt(r.residual,3)])))}<p class="table-note">Raw and prepared food units combined. Transfers do not identify the farm of origin after food is mixed. Residuals also include unobserved legacy legs and territory changes.</p>`;}
    else{const finances=turn.snapshot.finances[s.currency]||{};target.innerHTML=`<h3>Balances at end of turn ${s.turn} · ${esc(s.currency)}</h3>${table(['Holder','Hand cash','Deposits','Bank debt'],Object.entries(finances).filter(([k])=>k!=='banks').map(([k,v])=>cells([esc(label(k)),fmt(v.cash||0),fmt(v.deposits||0),fmt(v.bank_debt||0)])))}<h3>Banks serving the selected territory</h3>${table(['Bank capital', 'Deposit liabilities', 'Outstanding loan assets'],[cells([fmt(finances.banks?.capital||0),fmt(finances.banks?.deposit_liabilities||0),fmt(finances.banks?.loan_assets||0)])])}<p class="table-note">Bank capital and loan assets are not added to residents’ money supply. Shared banks are counted once, not once per tile.</p><details><summary>Show cash reconciliation and coverage gaps</summary>${table(['Holder','Opening','Recorded in','Recorded out','Closing','Unexplained / scope change'],turn.cash_bridge.filter(r=>r.currency===s.currency).map(r=>cells([esc(r.sector),fmt(r.opening),fmt(r.inflow||0),fmt(r.outflow||0),fmt(r.closing),fmt(r.residual,3)])))}<p>These are home-wallet cash bridges, not bank deposit or full balance-sheet reconciliations. Foreign-currency wallets are not included in the displayed money stock. A residual is shown, never silently turned into a transfer.</p></details>`;}
  }
  function industries(root,run,s,change){
    const map=new Map();for(const row of flowRows(run,s))for(const [name,v] of Object.entries(row.industries[s.currency]||{})){
      if(!map.has(name))map.set(name,{name,income:0,costs:0,loan_proceeds:0});for(const key of ['income','costs','loan_proceeds'])map.get(name)[key]+=v[key]||0;
    }const rows=[...map.values()].sort((a,b)=>(b.income-b.costs)-(a.income-a.costs));
    root.innerHTML=`<h2>Industry profitability</h2><p class="inline-help">Recorded operating income versus recognized costs, including consumed inputs, cash/scrip/accrued wages, taxes and interest. Loan proceeds and equity are excluded from profit.</p><div class="chart" id="industry-chart"></div><div id="industry-table"></div><p class="table-note">Incomplete operating accounting, not audited net profit. Select an industry to inspect its individual companies.</p>`;
    const choose=industry=>change({view:'companies',industry,company:null});C.butterfly(root.querySelector('#industry-chart'),rows,{unit:s.currency,onSelect:choose});
    root.querySelector('#industry-table').innerHTML=table(['Industry',`Income · ${s.currency}`,'Costs','Surplus','New loan cash'],rows.map(r=>`<tr><td><button class="link" data-industry="${esc(r.name)}">${esc(label(r.name))}</button></td><td class="numeric">${fmt(r.income)}</td><td class="numeric">${fmt(r.costs)}</td><td class="numeric ${r.income>=r.costs?'positive':'negative'}">${fmt(r.income-r.costs)}</td><td class="numeric">${fmt(r.loan_proceeds)}</td></tr>`));
    root.querySelectorAll('[data-industry]').forEach(b=>b.onclick=()=>choose(b.dataset.industry));
  }
  function debt(root,run,s,change){
    const points=windowRows(run,s),current=selected(run,s),bridge=current.debt_bridge[s.currency]||{},finances=current.snapshot.finances[s.currency]||{};
    const newLoans=sum(flowRows(run,s),r=>r.debt_bridge[s.currency]?.new_lending),paid=sum(flowRows(run,s),r=>r.debt_bridge[s.currency]?.principal_repaid);
    root.innerHTML=`<h2>Debt creation and debt service</h2><div class="stats">${stat('Bank debt outstanding',fmt(bridge.closing),s.currency)}${stat('New loan cash',fmt(newLoans),s.aggregation==='turn'?'Selected turn':'Selected range')}${stat('Principal repaid',fmt(paid),s.currency)}</div><div class="key" id="debt-key"></div><div class="chart" id="debt-chart"></div><div class="split"><section><h3>Debt held at turn ${s.turn}</h3>${table(['Borrower','Bank loans','Bonds','Wage arrears'],Object.entries(finances).filter(([k])=>k!=='banks').map(([k,v])=>cells([esc(label(k)),fmt(v.bank_debt||0),fmt(v.bond_debt||0),fmt(v.wage_arrears||0)])))}</section><section><h3>Bank-loan stock bridge · turn ${s.turn}</h3>${table(['Change',s.currency],['opening','new_lending','principal_repaid','writeoffs','other_change','closing'].map(k=>cells([esc(label(k)),fmt(bridge[k]||0,3)])))}<p class="table-note">Repayments and write-offs reduce debt. Other change includes membership, inheritance, conversions and missing principal splits; it is not labeled new credit.</p></section></div>`;
    const series=[{name:'New lending',points:points.map(r=>({x:r.turn,y:r.debt_bridge[s.currency]?.new_lending||0}))},{name:'Principal repaid (below zero)',points:points.map(r=>({x:r.turn,y:-(r.debt_bridge[s.currency]?.principal_repaid||0)}))}];C.legend(root.querySelector('#debt-key'),series);C.line(root.querySelector('#debt-chart'),series,{unit:s.currency+' per turn',selected:s.turn,onSelect:turn=>change({turn})});
  }
  function quantities(row,run,s){
    const f=row.snapshot.finances[s.currency]||{},pop=row.snapshot.population;
    const nonbank=Object.entries(f).filter(([k])=>k!=='banks').map(([,v])=>v);
    return {Population:pop,'Hand cash + deposits':sum(nonbank,v=>(v.cash||0)+(v.deposits||0)),'Bank debt':sum(nonbank,v=>v.bank_debt),
      'Recorded output (initial quotes)':sum(Object.entries(row.production||{}),([g,v])=>v*(run.initial.prices[g]||0)),
      'Food stock':sum(Object.values(row.snapshot.food),v=>v),'Territory (tiles)':row.snapshot.tiles.length};
  }
  function growth(root,run,s,change){
    const rows=windowRows(run,s),now=selected(run,s),base=rows[0];if(!base){C.empty(root);return;}
    const before=quantities(base,run,s),after=quantities(now,run,s),goods=Object.keys(run.initial.prices).sort();if(!goods.includes(s.good))s.good='food';
    root.innerHTML=`<h2>Quantity growth and quoted price inflation</h2><p class="inline-help">Quantity growth is separate from price inflation. Territory and a fixed starting resident cohort are retained so expansion is not confused with births or growth within the original area.</p><div class="key" id="growth-key"></div><div class="chart" id="growth-chart"></div>${table(['Quantity','Range start',`Turn ${s.turn}`,'Change','Per resident now'],Object.keys(before).map(k=>cells([esc(k),fmt(before[k]),fmt(after[k]),delta(after[k],before[k])==null?'—':fmt(delta(after[k],before[k]))+'%',fmt(after[k]/Math.max(1,after.Population),3)])))}<p class="table-note">Index: first selected turn = 100. A zero starting quantity has no percentage index. Output uses common initial local quotes, includes intermediate goods, and is not GDP. Money excludes bank capital and does not count loan assets again.</p><div class="metric-list"><span>Original resident cohort alive: <b>${fmt(now.snapshot.initial_cohort_alive,0)}</b> / ${fmt(run.initial.population,0)}</span><span>Population on original territory: <b>${fmt(now.snapshot.initial_territory_population,0)}</b></span></div><section class="section-divider"><h3>Quoted goods prices</h3><div class="subcontrols"><label>Good<select id="price-good">${goods.map(g=>`<option ${g===s.good?'selected':''} value="${esc(g)}">${esc(label(g))}</option>`).join('')}</select></label><label>Geography<select id="price-geography"><option value="fixed">Original territory</option><option value="current" ${s.priceGeography==='current'?'selected':''}>Current territory</option></select></label></div><div id="price-readout" class="readout"></div><div class="chart" id="price-chart"></div><p class="table-note">Mean recipe/reference quote, not a transaction-weighted CPI. Original territory keeps the geographical sample fixed while national borders change.</p></section>`;
    const series=Object.keys(before).map((name,i)=>({name,color:C.colors[i],points:rows.map(r=>({x:r.turn,y:before[name]?quantities(r,run,s)[name]/before[name]*100:null}))}));C.legend(root.querySelector('#growth-key'),series);C.line(root.querySelector('#growth-chart'),series,{unit:'Index · start = 100',selected:s.turn,onSelect:turn=>change({turn})});
    const field=s.priceGeography==='current'?'prices':'fixed_territory_prices',price=now.snapshot[field][s.good],basePrice=base.snapshot[field][s.good];
    root.querySelector('#price-readout').textContent=`${label(s.good)}: ${fmt(price,3)} ${run.metadata.currency} / unit · ${delta(price,basePrice)==null?'No positive starting quote':fmt(delta(price,basePrice))+'% since range start'}`;
    C.line(root.querySelector('#price-chart'),[{name:s.good,points:rows.map(r=>({x:r.turn,y:r.snapshot[field][s.good]??null}))}],{unit:run.metadata.currency+' / unit',selected:s.turn,onSelect:turn=>change({turn})});
    root.querySelector('#price-good').onchange=e=>change({good:e.target.value});root.querySelector('#price-geography').onchange=e=>change({priceGeography:e.target.value});
  }
  function performance(root,run,s,change){
    const rows=windowRows(run,s),now=selected(run,s),values=rows.map(r=>r.timing.step_seconds).sort((a,b)=>a-b);
    const avg=sum(values,v=>v)/values.length;
    const phaseNames=['opening','production','society','health','closeout','history and publication'];
    const phaseRows=phaseNames.map(k=>{const v=sum(rows,r=>r.timing.phases[k]);return cells([esc(label(k)),fmt(v,3),fmt(v/rows.length,3)]);});
    const other=sum(rows,r=>r.timing.step_seconds-sum(phaseNames,k=>r.timing.phases[k]));
    phaseRows.push(cells(['Other world / server work',fmt(other,3),fmt(other/rows.length,3)]));
    const overhead=[['Observer callbacks',sum(rows,r=>r.timing.observer_callbacks_seconds)/rows.length],['After-step collection',sum(rows,r=>r.timing.collection_seconds)/rows.length]];
    root.innerHTML=`<h2>How long a turn takes</h2>
      <p class="inline-help">Whole-world simulation step while inspecting one nation. Step time includes observer callbacks; collection and export occur outside it. Earlier concurrent audit wall times are not gameplay latency.</p>
      <div class="stats">${stat('Mean step',fmt(avg,3)+' s','Selected range')}${stat('95th percentile',fmt(values[Math.ceil(values.length*.95)-1],3)+' s')}${stat('Max step',fmt(values.at(-1),3)+' s')}${stat('Selected turn '+s.turn,fmt(now.timing.step_seconds,3)+' s')}</div>
      <div class="key" id="timing-key"></div><div class="chart" id="timing-chart"></div>
      <div class="split"><section><h3>Phase cost in selected range</h3>${table(['Phase','Total seconds','Mean per turn'],phaseRows)}
      <p class="table-note">Only sibling phases are listed. World-engine inclusive time contains these phases and must not be added again.</p></section>
      <section><h3>Measurement overhead</h3>${table(['Component','Mean seconds / turn'],overhead.map(([k,v])=>cells([esc(k),fmt(v,4)])))}<div id="control-timing"></div><div id="profile-summary"></div></section></div>
      <details><summary>Exact timings for every selected turn</summary>${table(['Turn','Step seconds','Callback seconds','Collection seconds'],rows.map(r=>cells([String(r.turn),fmt(r.timing.step_seconds,4),fmt(r.timing.observer_callbacks_seconds,4),fmt(r.timing.collection_seconds,4)])))}</details>`;
    const series=[{name:'Simulation step incl. callbacks',points:rows.map(r=>({x:r.turn,y:r.timing.step_seconds}))},{name:'After-step collection',points:rows.map(r=>({x:r.turn,y:r.timing.collection_seconds}))}];
    if(run.validation)series.push({name:'Unobserved control',color:C.colors[2],points:rows.map(r=>({x:r.turn,y:run.validation.control_step_seconds[r.turn-1]}))});
    C.legend(root.querySelector('#timing-key'),series);C.line(root.querySelector('#timing-chart'),series,{unit:'Seconds / turn',selected:s.turn,onSelect:turn=>change({turn})});
    if(run.validation){const v=run.validation;root.querySelector('#control-timing').innerHTML=`<h3>Unobserved control · same planning mode</h3><p>${fmt(v.control_mean_seconds,3)} s mean · ${fmt(v.control_p95_seconds,3)} s p95. Full game state and RNG ${v.state_matches&&v.rng_matches?'match':'DO NOT match'} after ${v.turns} turns.</p>${v.raw_state_hashes_match===false?'<p class="table-note">Three randomly named treaty identifiers are consistently renamed for the complete-state comparison. All other fields, quantities and relationships match. The displayed recording matches the verified repeat in every non-timing field and company history.</p>':''}`;}
    if(run.profile){root.querySelector('#profile-summary').innerHTML=`<h3>Late-turn profile · turn ${run.profile.turn}</h3>${table(['Function','Self seconds','Cumulative seconds'],run.profile.profile.top_self.slice(0,8).map(r=>cells([esc(r.file+':'+r.function),fmt(r.self_seconds,3),fmt(r.cumulative_seconds,3)])))}<p class="table-note">Separate extra turn with profiler overhead. Cumulative rows overlap; use measured step times above for latency.</p>`;}
  }
  window.EconomicViews={selected,windowRows,flowRows,aggregate,quantities,render(root,run,s,change){
    if(s.view==='money'||s.view==='food')flows(root,run,s,change,s.view);
    else if(s.view==='industries')industries(root,run,s,change);
    else if(s.view==='debt')debt(root,run,s,change);
    else if(s.view==='growth')growth(root,run,s,change);
    else if(s.view==='performance')performance(root,run,s,change);
  }};
})();
