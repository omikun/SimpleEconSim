/* Shared selection, safe offline loading and read-only recordings API. */
(() => {
  const C=window.EconomicCharts,{esc,label}=C;
  window.EconomicInspectorData={runs:{},companies:{},society:{},lineages:{}};
  let manifest,run,runId,request=0,companyRequest=0,resizeTimer;
  let state={view:'money',currency:'USD',from:1,to:100,turn:100,aggregation:'turn',flowKind:'all',within:false,
    good:'food',priceGeography:'fixed',industry:'all',query:'',company:null,
    metric:'net',personClass:'all',personQuery:'',person:null,lineage:null,hungerFilter:'underfed',hungerReason:'all',tile:'all',holderSector:'all'};
  const root=document.getElementById('content'),error=document.getElementById('error');
  const offline=!!window.ECONOMIC_INSPECTOR_MANIFEST;
  const scripts=new Map();
  const companyOrder=[];
  const detailOrder=[];
  const views=['money','food','industries','debt','growth','performance','companies','supply','distribution','hunger','unrest','lineage'];
  function readHash(){
    const query=new URLSearchParams(location.hash.slice(1));
    for(const key of ['view','metric'])if(query.has(key))state[key]=query.get(key);
    for(const key of ['turn','company','person','lineage'])if(query.has(key))state[key]=+query.get(key);
    if(query.has('turn')){state.from=1;state.to=run?.turns.at(-1).turn||1000;}
    if(query.has('run'))runId=query.get('run');
    if(query.has('person')){state.personClass='all';state.personQuery='';state.hungerReason='all';state.hungerFilter='all';if(!query.has('lineage'))state.lineage=null;}
    if(!views.includes(state.view))state.view='money';
  }
  function script(path){if(!scripts.has(path))scripts.set(path,new Promise((resolve,reject)=>{const e=document.createElement('script');e.src=path;e.onload=()=>{e.remove();resolve();};e.onerror=()=>{e.remove();scripts.delete(path);reject(new Error('Could not read recording: '+path));};document.head.append(e);}));return scripts.get(path);}
  async function json(url){const r=await fetch(url);const value=await r.json();if(!r.ok)throw new Error(value.error||'Could not read recording');return value;}
  async function detail(group,id){
    const key=runId+':'+id,cache=window.EconomicInspectorData[group];
    if(!cache[key]){
      if(offline)await script(`${window.ECONOMIC_DATA_ROOT}/${runId}/${group}/${id}.js`);
      else cache[key]=await json(`/api/economic-inspector/runs/${encodeURIComponent(runId)}/${group}/${id}`);
    }
    if(!cache[key])throw new Error('This recording has no '+group+' detail for '+id);
    const cacheKey=group+'|'+key,old=detailOrder.indexOf(cacheKey);if(old>=0)detailOrder.splice(old,1);detailOrder.push(cacheKey);
    while(detailOrder.length>2){const [oldGroup,oldKey]=detailOrder.shift().split('|');delete window.EconomicInspectorData[oldGroup][oldKey];const [oldRun,oldId]=oldKey.split(':');scripts.delete(`${window.ECONOMIC_DATA_ROOT}/${oldRun}/${oldGroup}/${oldId}.js`);}
    return cache[key];
  }
  function fail(e){error.hidden=false;error.textContent=e.message||String(e);}
  function save(){try{localStorage.setItem('coc-economic-inspector',JSON.stringify({runId,state}));}catch(_){}const q=new URLSearchParams({run:runId,view:state.view,turn:state.turn});for(const key of ['company','person','lineage','metric'])if(state[key])q.set(key,state[key]);history.replaceState(null,'','#'+q);}
  async function loadRun(id){
    const token=++request;++companyRequest;error.hidden=true;root.innerHTML='<p class="empty">Reading recording…</p>';
    try{
      let data;if(offline){await script(`${window.ECONOMIC_DATA_ROOT}/${id}/overview.js`);data=window.EconomicInspectorData.runs[id];}
      else data=await json('/api/economic-inspector/runs/'+encodeURIComponent(id));
      if(token!==request)return;
      if(data.schema_version!==1||!data.turns?.length)throw new Error('Recording has no supported turn data');
      run=data;runId=id;const max=run.turns.at(-1).turn;
      state.from=Math.max(1,Math.min(state.from,max));state.to=Math.max(state.from,Math.min(state.to,max));state.turn=Math.max(state.from,Math.min(state.turn,state.to));
      const currencies=[...new Set([run.metadata.currency,...run.turns.flatMap(r=>[...Object.keys(r.snapshot.finances),...Object.keys(r.snapshot.society?.money||{})])])].sort();if(!currencies.includes(state.currency))state.currency=run.metadata.currency;
      document.getElementById('currency').innerHTML=currencies.map(u=>`<option ${u===state.currency?'selected':''}>${esc(u)}</option>`).join('');
      document.getElementById('run-description').textContent=`${run.metadata.nation} · seed ${run.metadata.seed} · ${label(run.metadata.mode)} planning · ${max} turns`;
      document.getElementById('source').textContent=`Runtime ${run.metadata.git_head.slice(0,7)} · source ${run.metadata.source_unchanged?'unchanged during recording':'changed during recording'}`;
      document.getElementById('recording').value=id;render();
    }catch(e){if(token===request){fail(e);root.innerHTML='<p class="empty">No recording loaded.</p>';}}
  }
  function change(patch){if(!run)return;state={...state,...patch};if(patch.view)state.flowKind='all';state.from=Math.max(1,Math.min(+state.from||1,run.turns.at(-1).turn));state.to=Math.max(state.from,Math.min(+state.to||state.from,run.turns.at(-1).turn));state.turn=Math.max(state.from,Math.min(+state.turn||state.from,state.to));save();render();}
  async function companies(){
    const industries=[...new Set(run.companies.flatMap(c=>c.industries||[c.industry]))].sort();
    let list=run.companies.filter(c=>(state.industry==='all'||(c.industries||[c.industry]).includes(state.industry))&&`${c.name} ${c.id}`.toLowerCase().includes(state.query.toLowerCase()));
    const surplus=c=>c.surplus_by_currency?.[state.currency]??c.surplus??0;
    list.sort((a,b)=>Math.abs(surplus(b))-Math.abs(surplus(a)));
    if(!list.some(c=>c.id===+state.company))state.company=(list.find(c=>c.first_turn<=state.turn&&c.last_turn>=state.turn)||list[0])?.id||null;
    root.innerHTML=`<h2>Company decisions, in context</h2><p class="inline-help">Every recorded company turn, including closures and no-action decisions. Actual conditions and results are separate from planner forecasts.</p><div class="subcontrols company-controls"><label>Industry<select id="company-industry"><option value="all">All industries</option>${industries.map(i=>`<option value="${esc(i)}" ${i===state.industry?'selected':''}>${esc(label(i))}</option>`).join('')}</select></label><label>Find company<input id="company-query" type="search" value="${esc(state.query)}" placeholder="Name or ID"></label><label>Company (${list.length})<select id="company-select">${list.map(c=>`<option value="${c.id}" ${c.id===+state.company?'selected':''}>${esc(c.name)} · #${c.id}</option>`).join('')}</select></label></div><div id="company-detail"><p class="empty">${list.length?'Reading company history…':'No companies match this selection.'}</p></div>`;
    root.querySelector('#company-industry').onchange=e=>change({industry:e.target.value,company:null});
    root.querySelector('#company-query').onchange=e=>change({query:e.target.value,company:null});
    root.querySelector('#company-select').onchange=e=>change({company:+e.target.value});
    if(!state.company)return;
    const id=state.company,token=++companyRequest,key=runId+':'+id;
    try{
      let company=window.EconomicInspectorData.companies[key];if(!company){
        if(offline){await script(`${window.ECONOMIC_DATA_ROOT}/${runId}/companies/${id}.js`);company=window.EconomicInspectorData.companies[key];}
        else{company=await json(`/api/economic-inspector/runs/${encodeURIComponent(runId)}/companies/${id}`);window.EconomicInspectorData.companies[key]=company;}
      }
      if(token!==companyRequest||state.view!=='companies'||id!==state.company)return;
      if(!company)throw new Error('No company history was found');
      const previous=companyOrder.indexOf(key);if(previous>=0)companyOrder.splice(previous,1);companyOrder.push(key);
      while(companyOrder.length>4){const old=companyOrder.shift();delete window.EconomicInspectorData.companies[old];const [oldRun,oldId]=old.split(':');scripts.delete(`${window.ECONOMIC_DATA_ROOT}/${oldRun}/companies/${oldId}.js`);}
      window.EconomicCompany.render(root.querySelector('#company-detail'),company,state,change);
    }catch(e){if(token===companyRequest)fail(e);}
  }
  async function social(){
    const token=++companyRequest;
    if(!run.social_details){root.innerHTML='<h2>More detail needs a new recording</h2><p class="empty">This older recording does not contain individual balances or social evidence. Select the expanded recording.</p>';return;}
    root.innerHTML='<p class="empty">Reading people and institutions for this turn…</p>';
    try{
      const data=await detail('society',state.turn);
      if(token!==companyRequest)return;
      if(state.view==='supply')window.EconomicDistribution.supply(root,run,state,change,data);
      else if(state.view==='distribution')window.EconomicDistribution.render(root,run,state,data,change);
      else if(state.view==='hunger')window.EconomicSociety.hunger(root,run,state,data,change);
      else if(state.view==='unrest')window.EconomicSociety.unrest(root,run,state,data,change);
      else{
        const family=window.EconomicLineage.choose(run,state,data);
        const history=family&&run.lineages?await detail('lineages',family):null;
        if(token!==companyRequest)return;
        window.EconomicLineage.render(root,run,state,data,history,change);
      }
    }catch(e){if(token===companyRequest)fail(e);}
  }
  function render(){
    if(!run)return;++companyRequest;
    for(const b of document.querySelectorAll('[data-view]'))b.setAttribute('aria-pressed',String(b.dataset.view===state.view));
    for(const [id,value] of [['from-turn',state.from],['to-turn',state.to],['turn',state.turn],['currency',state.currency],['aggregation',state.aggregation]])document.getElementById(id).value=value;
    document.getElementById('turn-label').textContent=state.turn;document.getElementById('turn').min=state.from;document.getElementById('turn').max=state.to;
    document.getElementById('from-turn').max=run.turns.at(-1).turn;document.getElementById('to-turn').max=run.turns.at(-1).turn;
    document.getElementById('currency').disabled=['food','performance','unrest'].includes(state.view);
    document.getElementById('aggregation').disabled=['companies','growth','performance','supply','distribution','hunger','unrest','lineage'].includes(state.view);
    document.getElementById('previous-turn').disabled=state.turn<=state.from;document.getElementById('next-turn').disabled=state.turn>=state.to;
    const row=window.EconomicViews.selected(run,state),period=state.aggregation==='range'&&['money','food','industries','debt'].includes(state.view)?`Turns ${state.from}–${state.to}`:`Turn ${state.turn}`;
    document.getElementById('coverage').textContent=`${period} · ${row.snapshot.tiles.length} national tiles · ${C.fmt(row.snapshot.population,0)} living residents · ${row.territory_added.length?'gained '+row.territory_added.join(', '):'no territory gained this turn'}${row.territory_removed.length?' · lost '+row.territory_removed.join(', '):''}`;
    if(state.view==='companies')companies();
    else if(['supply','distribution','hunger','unrest','lineage'].includes(state.view))social();
    else window.EconomicViews.render(root,run,state,change);
  }
  async function start(){
    try{try{const saved=JSON.parse(localStorage.getItem('coc-economic-inspector'));if(saved){state={...state,...saved.state};runId=saved.runId;}}catch(_){}
      readHash();
      manifest=offline?window.ECONOMIC_INSPECTOR_MANIFEST:await json('/api/economic-inspector/index');
      if(!manifest.runs.length){root.innerHTML='<h2>No recordings yet</h2><p class="empty">Record a nation with scripts/record_nation_economy.py, then reopen this inspector.</p>';document.getElementById('run-description').textContent='No recording available';return;}
      if(!manifest.runs.some(r=>r.id===runId))runId=manifest.runs[0].id;
      document.getElementById('recording').innerHTML=manifest.runs.map(r=>`<option value="${esc(r.id)}">${esc(r.nation)} · ${label(r.mode)} · seed ${r.seed}</option>`).join('');
      if(offline)document.getElementById('back-to-game').hidden=true;
      await loadRun(runId);
    }catch(e){fail(e);}
  }
  document.querySelectorAll('[data-view]').forEach(b=>b.onclick=()=>change({view:b.dataset.view}));
  document.getElementById('recording').onchange=e=>loadRun(e.target.value);
  for(const [id,key] of [['currency','currency'],['aggregation','aggregation'],['from-turn','from'],['to-turn','to'],['turn','turn']])document.getElementById(id).onchange=e=>change({[key]:['from','to','turn'].includes(key)?+e.target.value:e.target.value});
  document.getElementById('previous-turn').onclick=()=>change({turn:state.turn-1});document.getElementById('next-turn').onclick=()=>change({turn:state.turn+1});
  window.addEventListener('hashchange',()=>{if(!run)return;const previous=runId;readHash();if(!manifest.runs.some(r=>r.id===runId))runId=previous;if(runId!==previous)loadRun(runId);else change({});});
  window.addEventListener('resize',()=>{clearTimeout(resizeTimer);resizeTimer=setTimeout(render,150);});
  window.EconomicInspector={get state(){return state;},get run(){return run;},change,loadRun};start();
})();
