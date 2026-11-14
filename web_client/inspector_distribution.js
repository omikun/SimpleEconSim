/* Currency holdings and personal distributions, using actual observed balances. */
(() => {
  const C=window.EconomicCharts,{esc,fmt,label,stat,table,cells}=C;
  const account=(p,s)=>p.accounts[s.currency]||{};
  const metric=(p,s)=>s.metric==='earned'?(p.income?.[s.currency]?.earned||0):(account(p,s)[s.metric]||0);
  const personButton=p=>`<button class="link" data-person="${p.id}">${esc(p.name)} · #${p.id}</button>`;
  const evidence=rows=>rows.length?rows.map(e=>`<details><summary>${esc(label(e.kind))} · ${esc(e.tile||'')}</summary><pre>${esc(JSON.stringify(e,null,2))}</pre></details>`).join(''):'<p class="table-note">No source evidence was emitted for this selection.</p>';
  function bindPeople(root,change,view){root.querySelectorAll('[data-person]').forEach(b=>b.onclick=()=>change({person:+b.dataset.person,...(view?{view}:{})}));}
  function personCard(root,p,s,change){
    if(!p){root.innerHTML='<p class="empty">Select a person to inspect their balances.</p>';return;}
    const a=account(p,s),n=p.nutrition||{},income=p.income?.[s.currency]||{};
    root.innerHTML=`<h3>${esc(p.name)} · #${p.id}</h3><p class="table-note">${esc(label(p.social_class))} · ${esc(p.tile)} · parent ${p.parent==null?'not recorded':'#'+p.parent}</p>
      <div class="stats">${stat('Net assets',fmt(a.net),s.currency+' · includes owned-company equity')}${stat('Money held',fmt(a.liquid),s.currency)}${stat('Debt',fmt(a.debt),s.currency)}</div>
      ${table(['Balance-sheet component',s.currency],['cash','deposits','inventory','claims','company_equity','bank_debt','store_debt','wage_debt','tax_debt','obligation_debt'].map(k=>cells([esc(label(k)),fmt(a[k]||0)])))}
      <p class="table-note">${p.companies.length} companies controlled · ${p.land.length} titled plots (${fmt(p.land.reduce((v,l)=>v+l.fraction,0),3)} tile-equivalents). Land is not assigned an invented market price.</p>
      <details><summary>Company and land control</summary><p>Company IDs: ${esc(p.companies.map(id=>'#'+id).join(', ')||'none')}</p>${table(['Titled plot','Tile','Tile fraction','Tenure'],p.land.map(l=>cells([esc(l.id),esc(l.tile),fmt(l.fraction,3),esc(l.tenure)])))}</details>
      <h3>Recorded earned receipts this turn</h3>${table(['Source',s.currency],Object.entries(income.sources||{}).map(([k,v])=>cells([esc(label(k)),fmt(v)])))}
      <p class="table-note">Includes valued in-kind crop rents and gross sales before business costs. Loans, inheritance and bank withdrawals are excluded; this is not disposable household income. Recorded operating balance after recognized costs: ${fmt(income.operating_balance||0)} ${esc(s.currency)}.</p>
      <h3>Nutrition and organizing</h3><div class="company-condition"><div><span>Calorie deficit</span><strong>${fmt(n.deficit,0)} kcal</strong></div><div><span>Body energy reserve</span><strong>${fmt(n.reserve,0)} kcal</strong></div><div><span>Food held after turn</span><strong>${fmt(n.food,2)} units</strong></div><div><span>Striking / revolting</span><strong>${n.striking?'Yes':'No'} / ${n.revolting?'Yes':'No'}</strong></div></div>
      <button id="person-family">Inspect this family</button><details><summary>Source events for this person (${p.evidence?.length||0})</summary>${evidence(p.evidence||[])}</details>`;
    root.querySelector('#person-family').onclick=()=>change({view:'lineage',person:p.id,lineage:null});
  }
  function ring(root,groups,choose){
    const values=Object.entries(groups).filter(([,v])=>v>0),total=values.reduce((n,[,v])=>n+v,0);
    if(!total){C.empty(root,'No positive money holdings.');return;}
    const {s,w}=C.svg(root,280,'Share of resident money held by each sector. Select a segment to inspect holders.');
    const r=90,circ=2*Math.PI*r;let offset=0;
    values.forEach(([name,value],i)=>{
      const arc=C.node('circle',{cx:w/2,cy:135,r,fill:'none',stroke:C.sectorColors[name]||C.colors[i%C.colors.length],
        'stroke-width':35,'stroke-dasharray':`${value/total*circ} ${circ}`,'stroke-dashoffset':-offset,transform:`rotate(-90 ${w/2} 135)`,class:'mark',tabindex:0,role:'button','aria-label':`${name}: ${fmt(value)} (${fmt(value/total*100)}%)`});
      arc.append(C.node('title',{},`${name}: ${fmt(value)} · ${fmt(value/total*100)}%`));arc.onclick=()=>choose(name);arc.onkeydown=e=>{if(['Enter',' '].includes(e.key)){e.preventDefault();choose(name);}};
      s.append(arc);offset+=value/total*circ;
    });
    s.append(C.node('text',{x:w/2,y:132,'text-anchor':'middle',class:'axis-label'},C.compact(total)));
    s.append(C.node('text',{x:w/2,y:153,'text-anchor':'middle'},'resident money'));
  }
  function supply(root,run,s,change,data){
    const rows=window.EconomicViews.windowRows(run,s),now=window.EconomicViews.selected(run,s);
    const money=now.snapshot.society?.money[s.currency];
    if(!money){C.empty(root,'This recording does not include expanded money holdings.');return;}
    const groups=money.sectors;
    const holders=(data?.holders||[]).filter(p=>s.holderSector==='all'||!s.holderSector||p.sector===s.holderSector)
      .sort((a,b)=>(account(b,s).liquid||0)-(account(a,s).liquid||0));
    root.innerHTML=`<h2>Money supply: the total and who holds it</h2><p class="inline-help">Money held means cash, all currency wallets and customer deposits in the selected currency. Each actor and shared bank is counted once. Loan balances and company equity are not added to money.</p>
      <div class="stats">${stat('Residents hold',fmt(money.domestic),s.currency)}${stat('All-world holders',fmt(money.world),s.currency)}${stat('National share',fmt(money.domestic/money.world*100)+'%','of all-world customer money')}${stat('Conserved currency',fmt(money.conserved_total),s.currency+' · model audit measure')}</div>
      <div class="split"><div><div id="supply-ring" class="chart"></div><div id="supply-key" class="key"></div></div><section><h3>Resident holdings at turn ${s.turn}</h3>${table(['Sector',s.currency,'Share'],Object.entries(groups).map(([k,v])=>cells([`<button class="link" data-sector="${esc(k)}">${esc(label(k))}</button>`,fmt(v),fmt(v/money.domestic*100)+'%'])))}<p class="table-note">Customer money can expand with lending. Conserved currency is the model's separate audit measure: cash/wallets plus bank backing cash and FX reserves, without counting customer deposit claims again.</p></section></div>
      <div id="supply-trend-key" class="key"></div><div id="supply-trend" class="chart"></div>
      <h3>Who has the money</h3><div class="subcontrols"><label>Holder sector<select id="holder-sector"><option value="all">All resident holders</option>${Object.keys(groups).map(k=>`<option ${s.holderSector===k?'selected':''} value="${esc(k)}">${esc(label(k))}</option>`).join('')}</select></label></div>
      <div class="rank-table">${table(['Holder','Sector','Cash / wallets','Deposits','Total money'],holders.map(p=>cells([p.sector==='agents'?personButton(p):esc(p.name)+' · #'+p.id,esc(label(p.sector)),fmt(account(p,s).cash||0),fmt(account(p,s).deposits||0),fmt(account(p,s).liquid||0)])))}</div>
      <h3>Banks serving this nation</h3>${table(['Native currency','Capital','Backing cash','FX pool','FX reserves','Deposit claims','Loan assets'],money.banks.map(b=>cells([esc(b.currency),fmt(b.capital),fmt(b.backing_cash),fmt(b.fx_pool),esc(Object.entries(b.reserves).map(([c,v])=>`${c} ${fmt(v)}`).join(', ')||'0'),fmt(b.deposits),fmt(b.loans)])))}<p class="table-note">Bank backing cash follows the model's capital + deposits − loans formula. Bank capital is not an identifiable person's shareholding; the model has no shareholder register.</p>`;
    const choose=holderSector=>change({holderSector});
    ring(root.querySelector('#supply-ring'),groups,choose);C.legend(root.querySelector('#supply-key'),Object.keys(groups).map(name=>({name,color:C.sectorColors[name]})));
    root.querySelectorAll('[data-sector]').forEach(b=>b.onclick=()=>choose(b.dataset.sector));root.querySelector('#holder-sector').onchange=e=>choose(e.target.value);
    const series=[['Resident customer money','domestic'],['World customer money','world'],['Conserved currency','conserved_total']].map(([name,key])=>({name,points:rows.map(r=>({x:r.turn,y:r.snapshot.society?.money[s.currency]?.[key]??null}))}));
    C.legend(root.querySelector('#supply-trend-key'),series);C.line(root.querySelector('#supply-trend'),series,{unit:s.currency,selected:s.turn,onSelect:turn=>change({turn})});
    bindPeople(root,change,'distribution');
  }
  function render(root,run,s,data,change){
    const choices={net:'Net wealth',liquid:'Money held',debt:'Debt owed',earned:'Earned receipts this turn'};
    if(!choices[s.metric])s.metric='net';
    const all=data.people,classes=[...new Set(all.map(p=>p.social_class))].sort();
    const people=all.filter(p=>(s.personClass==='all'||s.personClass===p.social_class)&&`${p.name} ${p.id}`.toLowerCase().includes((s.personQuery||'').toLowerCase())).sort((a,b)=>metric(b,s)-metric(a,s));
    const values=people.map(p=>metric(p,s)).sort((a,b)=>a-b),total=values.reduce((a,b)=>a+b,0),positive=values.reduce((a,b)=>a+Math.max(0,b),0);
    const n=values.length,median=n?(values[Math.floor((n-1)/2)]+values[Math.ceil((n-1)/2)])/2:null;
    const gini=total>0&&!values.some(v=>v<0)?2*values.reduce((a,v,i)=>a+(i+1)*v,0)/(n*total)-(n+1)/n:null;
    const share=positive?values.slice(-Math.ceil(n/10)).reduce((a,b)=>a+Math.max(0,b),0)/positive*100:null;
    if(!people.some(p=>p.id===+s.person))s.person=people[0]?.id||null;
    root.innerHTML=`<h2>Income, wealth and debt distribution</h2><p class="inline-help">Living individual residents, including children. Corporations and institutions are separate holders in Money supply. Net wealth includes locally quoted inventory and positive book equity in owned firms; land is shown as control, without a made-up valuation.</p>
      <div class="subcontrols"><label>Measure<select id="distribution-metric">${Object.entries(choices).map(([k,v])=>`<option ${k===s.metric?'selected':''} value="${k}">${v}</option>`).join('')}</select></label><label>Social class<select id="person-class"><option value="all">All classes</option>${classes.map(k=>`<option ${k===s.personClass?'selected':''} value="${esc(k)}">${esc(label(k))}</option>`).join('')}</select></label><label>Find person<input type="search" id="person-query" value="${esc(s.personQuery||'')}" placeholder="Name or ID"></label></div>
      <div class="stats">${stat('People',fmt(n,0))}${stat('Total',fmt(total),s.currency)}${stat('Median',fmt(median),s.currency)}${stat('Below zero',fmt(values.filter(v=>v<0).length,0),'signed model balances are retained')}${stat('Gini',fmt(gini,3),'undefined with negative values or zero total')}${stat('Top 10% share',share==null?'—':fmt(share)+'%','of positive holdings in this filter')}</div>
      <h3>${esc(choices[s.metric])} by population percentile</h3><div id="percentile-chart" class="chart"></div><p class="table-note">Sorted individual values, including zero and negative balances; this is not an average by decile. Income is recorded wages, rent, dividends and gross sales, excluding financing and inheritance. Net assets omit unpriced land, foreign cargo, owner-loan claims and unregistered bank ownership.</p>
      <div class="split"><section><h3>Ranked people · ${esc(s.currency)}</h3><div class="rank-table">${table(['Person','Class',choices[s.metric]],people.map(p=>cells([personButton(p),esc(label(p.social_class)),fmt(metric(p,s))])))}</div></section><section id="person-detail"></section></div>`;
    const points=values.map((y,i)=>({x:n===1?100:i/(n-1)*100,y}));
    C.line(root.querySelector('#percentile-chart'),[{name:choices[s.metric],points}],{unit:s.currency,xLabel:'Population percentile',onSelect:percentile=>{if(n)change({person:people[n-1-Math.round(percentile/100*(n-1))].id});}});
    for(const [id,key] of [['distribution-metric','metric'],['person-class','personClass'],['person-query','personQuery']])root.querySelector('#'+id).onchange=e=>change({[key]:e.target.value});
    bindPeople(root,change);personCard(root.querySelector('#person-detail'),people.find(p=>p.id===+s.person),s,change);
  }
  window.EconomicDistribution={account,metric,personButton,personCard,bindPeople,evidence,supply,render};
})();
