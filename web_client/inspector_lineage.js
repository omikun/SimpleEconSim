/* Parent-linked families: resident wealth without adding firms twice. */
(() => {
  const C=window.EconomicCharts,D=window.EconomicDistribution,{esc,fmt,stat,table,cells}=C;
  function roots(run){
    const map=new Map((run.ancestry||[]).map(p=>[p.id,p])),result=new Map();
    for(const p of map.values()){
      let current=p,seen=new Set();
      while(current?.parent!=null&&!seen.has(current.id)){seen.add(current.id);current=map.get(current.parent)||{id:current.parent};}
      result.set(p.id,current.id);
    }
    return {map,result};
  }
  function families(run,s,data){
    const ancestry=roots(run),groups=new Map();
    for(const person of data.people){
      const root=ancestry.result.get(person.id)??person.id;
      if(!groups.has(root))groups.set(root,{root,name:ancestry.map.get(root)?.name||'Family #'+root,people:[],net:0,liquid:0,debt:0,companies:new Set(),land:0});
      const family=groups.get(root),a=D.account(person,s);family.people.push(person);
      for(const key of ['net','liquid','debt'])family[key]+=a[key]||0;
      person.companies.forEach(id=>family.companies.add(id));family.land+=person.land.reduce((n,p)=>n+p.fraction,0);
    }
    return [...groups.values()].sort((a,b)=>b.net-a.net);
  }
  function choose(run,s,data){
    const list=families(run,s,data),selected=data.people.find(p=>p.id===+s.person);
    if(s.lineage==null&&selected)s.lineage=roots(run).result.get(selected.id);
    if(!list.some(f=>f.root===+s.lineage))s.lineage=list[0]?.root||null;
    return s.lineage;
  }
  function render(root,run,s,data,history,change){
    const list=families(run,s,data),ancestry=roots(run),family=list.find(f=>f.root===+s.lineage),leader=list[0];
    if(!family){C.empty(root,'No living resident families at this boundary.');return;}
    const richest=[...data.people].sort((a,b)=>(D.account(b,s).net||0)-(D.account(a,s).net||0))[0];
    const current=new Map(data.people.map(p=>[p.id,p]));
    const nodes=[...ancestry.map.values()].filter(p=>ancestry.result.get(p.id)===family.root&&p.birth<=s.turn);
    function depth(p){let n=0,seen=new Set();while(p?.parent!=null&&!seen.has(p.id)){seen.add(p.id);p=ancestry.map.get(p.parent);n++;}return n;}
    const children=new Map(),nodeIds=new Set(nodes.map(p=>p.id)),ordered=[];
    for(const p of nodes){if(!children.has(p.parent))children.set(p.parent,[]);children.get(p.parent).push(p);}
    function visit(p){ordered.push(p);for(const child of (children.get(p.id)||[]).sort((a,b)=>a.birth-b.birth||a.id-b.id))visit(child);}
    nodes.filter(p=>!nodeIds.has(p.parent)).sort((a,b)=>a.id-b.id).forEach(visit);
    const events=(history?.estates||[]).filter(e=>e.recorded_turn>=s.from&&e.recorded_turn<=s.turn);
    root.innerHTML=`<h2>Wealth and lineage: who is the big dog?</h2><p class="inline-help">Families follow the model's single recorded parent chain to an earliest known ancestor. Rankings sum living residents' net assets in ${esc(s.currency)}, including owned-company book equity once. Family ties do not imply a shared household or pooled finances.</p>
      <div class="stats">${stat('Leading family',leader?.name||'—',fmt(leader?.net)+' '+s.currency)}${stat('Richest individual',richest?.name||'—',fmt(richest?D.account(richest,s).net:null)+' '+s.currency)}${stat('Resident families',fmt(list.length,0))}</div>
      <div class="split"><section><h3>Family leaderboard · turn ${s.turn}</h3><div class="rank-table">${table(['Family root','Living residents','Net assets','Debt','Firms','Land tiles'],list.map(f=>cells([`<button class="link" data-family="${f.root}">${esc(f.name)} · #${f.root}</button>`,fmt(f.people.length,0),fmt(f.net),fmt(f.debt),fmt(f.companies.size,0),fmt(f.land,3)])))}</div></section><section><h3>Selected family: ${esc(family.name)}</h3><div class="stats">${stat('Net assets',fmt(family.net),s.currency)}${stat('Money held',fmt(family.liquid),s.currency)}${stat('Debt',fmt(family.debt),s.currency)}</div><div id="family-key" class="key"></div><div id="family-chart" class="chart"></div><p class="table-note">Family history follows residents inside current national scope. Migration and territory changes can change the total. Closed firms can retain book assets; that does not prove they are profitable or saleable.</p></section></div>
      <section class="section-divider"><h3>Parent links and wealth at turn ${s.turn}</h3><p class="table-note">Children follow their parent, indented by generation; each row gives the parent ID explicitly. Ancestors outside the current resident population show links only, without assigning them a current balance.</p><div class="family-tree">${ordered.map(p=>{const person=current.get(p.id);return `<div class="family-node" style="padding-left:${Math.min(depth(p),5)*12}px"><div>${p.parent==null?'':'↳ '}${person?D.personButton(person):esc(p.name)+' · #'+p.id}<small>Parent ${p.parent==null?'not recorded':'#'+p.parent} · birth turn ${p.birth}${person?' · '+esc(person.tile):' · outside current living resident scope'}</small></div><div class="numeric">${person?fmt(D.account(person,s).net)+' '+esc(s.currency):'—'}</div></div>`;}).join('')}</div></section>
      <section id="family-person" class="section-divider"></section><section class="section-divider"><h3>Recorded inheritance and succession · through turn ${s.turn}</h3><p class="table-note">Cash, deposits, physical goods, company ownership and inherited debt are separate event types. These are realized source events; parent links alone are not counted as transfers.</p>${events.length?D.evidence(events):'<p class="empty">No recorded inheritance event for this family in the selected period.</p>'}</section>`;
    root.querySelectorAll('[data-family]').forEach(b=>b.onclick=()=>change({lineage:+b.dataset.family,person:null}));
    D.bindPeople(root,change);
    const selected=family.people.find(p=>p.id===+s.person)||family.people.slice().sort((a,b)=>(D.account(b,s).net||0)-(D.account(a,s).net||0))[0];
    D.personCard(root.querySelector('#family-person'),selected,s,change);
    const rows=(history?.turns||[]).filter(r=>r.turn>=s.from&&r.turn<=s.to);
    const series=['net','liquid','debt'].map(key=>({name:{net:'Net assets',liquid:'Money held',debt:'Debt'}[key],points:rows.map(r=>({x:r.turn,y:r.accounts[s.currency]?.[key]||0}))}));
    if(rows.length){C.legend(root.querySelector('#family-key'),series);C.line(root.querySelector('#family-chart'),series,{unit:s.currency,selected:s.turn,onSelect:turn=>change({turn})});}
    else C.empty(root.querySelector('#family-chart'),'Family history will appear after the recording is finalized.');
  }
  window.EconomicLineage={choose,render,roots,families};
})();
