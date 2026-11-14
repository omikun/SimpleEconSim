/* Small responsive SVG charts; no network libraries or generated values. */
(() => {
  const ns='http://www.w3.org/2000/svg';
  const colors=['var(--cyan)','var(--green)','var(--gold)','var(--purple)','var(--orange)','var(--red)'];
  const sectorColors={corporations:colors[0],agents:colors[1],government:colors[2],banks:colors[3],charities:colors[4],
    'household stock':colors[1],'company food':colors[0],'government food':colors[2],'farm stores':colors[3],
    'food produced':colors[1],'commons gathered':colors[1],'citizens consumed':colors[4]};
  const esc=value=>window.CoCUIUtils.escapeHtml(String(value??''));
  const fmt=(value,digits=1)=>value==null||!Number.isFinite(+value)?'—':(+value).toLocaleString(undefined,{maximumFractionDigits:digits});
  const compact=value=>Math.abs(value)>=1e6?fmt(value/1e6,1)+'m':Math.abs(value)>=1e3?fmt(value/1e3,1)+'k':fmt(value,2);
  const label=value=>String(value).replaceAll('_',' ');
  function node(tag,attrs={},text){const e=document.createElementNS(ns,tag);for(const [k,v] of Object.entries(attrs))e.setAttribute(k,v);if(text!=null)e.textContent=text;return e;}
  function svg(container,height,summary){const width=Math.max(260,container.clientWidth);container.replaceChildren();const s=node('svg',{viewBox:`0 0 ${width} ${height}`,width,height,role:'img','aria-label':summary});s.append(node('title',{},summary));container.append(s);return {s,w:width,h:height};}
  function empty(container,text='No recorded values in this selection.'){container.innerHTML=`<p class="empty">${esc(text)}</p>`;}
  function legend(container,series){container.innerHTML=series.map((s,i)=>`<span><i style="background:${s.color||colors[i%colors.length]}"></i>${esc(s.name)}</span>`).join('');}
  function circle(container,edges,{unit='',onSelect=()=>{}}={}){
    if(!edges.length){empty(container,'No transfers match these filters.');return;}
    const names=[...new Set(edges.flatMap(e=>[e.source,e.target]))];
    const {s,w,h}=svg(container,Math.max(360,Math.min(520,container.clientWidth*.85)),`Directed ${unit} transfers between ${names.length} groups. Exact values are in the adjacent list.`);
    const cx=w/2,cy=h/2,r=Math.min(w*.32,h*.34),max=Math.max(...edges.map(e=>e.value),1);
    const positions=new Map(names.map((n,i)=>{const a=-Math.PI/2+i*2*Math.PI/names.length;return [n,{x:cx+Math.cos(a)*r,y:cy+Math.sin(a)*r,a}];}));
    const defs=node('defs');s.append(defs);
    edges.slice().sort((a,b)=>b.value-a.value).forEach((e,i)=>{
      const a=positions.get(e.source),b=positions.get(e.target),color=sectorColors[e.source]||'var(--muted)';
      const id=`arrow-${Math.random().toString(36).slice(2)}`;const marker=node('marker',{id,viewBox:'0 0 10 10',refX:9,refY:5,markerWidth:5,markerHeight:5,orient:'auto',markerUnits:'userSpaceOnUse'});
      marker.append(node('path',{d:'M 0 0 L 10 5 L 0 10 Z',fill:color}));defs.append(marker);
      let d;if(e.source===e.target)d=`M ${a.x-5} ${a.y} C ${a.x-45} ${a.y-50},${a.x+45} ${a.y-50},${a.x+5} ${a.y}`;
      else{const dx=b.x-a.x,dy=b.y-a.y,len=Math.hypot(dx,dy);d=`M ${a.x+dx/len*12} ${a.y+dy/len*12} Q ${cx-dy*.08} ${cy+dx*.08} ${b.x-dx/len*14} ${b.y-dy/len*14}`;}
      const p=node('path',{d,fill:'none',stroke:color,'stroke-width':Math.max(.8,e.value/max*24),opacity:.45,'marker-end':`url(#${id})`,class:'mark'});
      p.append(node('title',{},`${label(e.source)} → ${label(e.target)} · ${label(e.kind)} · ${fmt(e.value,3)} ${unit}`));p.addEventListener('click',()=>onSelect(e));s.append(p);
    });
    for(const [name,p] of positions){
      s.append(node('circle',{cx:p.x,cy:p.y,r:7,fill:sectorColors[name]||'var(--muted)'}));
      let x=Math.min(w-5,Math.max(5,p.x+Math.cos(p.a)*22));const y=p.y+Math.sin(p.a)*25;
      const anchor=Math.cos(p.a)>.25?'start':Math.cos(p.a)<-.25?'end':'middle';
      const words=label(name).split(' ');const lines=label(name).length>14?[words.slice(0,Math.ceil(words.length/2)).join(' '),words.slice(Math.ceil(words.length/2)).join(' ')]:[label(name)];
      const textWidth=Math.max(...lines.map(l=>l.length))*6.8;
      if(anchor==='end')x=Math.max(textWidth+4,x);if(anchor==='start')x=Math.min(w-textWidth-4,x);
      lines.forEach((line,i)=>s.append(node('text',{x,y:y+i*14,'text-anchor':anchor,class:'axis-label'},line)));
    }
    s.append(node('text',{x:cx,y:cy-3,'text-anchor':'middle',class:'axis-label'},'Recorded transfers'));
    s.append(node('text',{x:cx,y:cy+17,'text-anchor':'middle'},`${compact(edges.reduce((n,e)=>n+e.value,0))} ${unit}`));
  }
  function line(container,series,{unit='',selected,onSelect=()=>{}}={}){
    const all=series.flatMap(s=>s.points.filter(p=>p.y!=null&&Number.isFinite(p.y)));
    if(!all.length){empty(container);return;}
    const {s,w,h}=svg(container,285,`${series.map(s=>s.name).join(', ')} by turn, measured in ${unit}.`);
    const pad={l:58,r:18,t:22,b:40},x0=Math.min(...all.map(p=>p.x)),x1=Math.max(...all.map(p=>p.x));
    let y0=Math.min(0,...all.map(p=>p.y)),y1=Math.max(...all.map(p=>p.y));if(y0===y1)y1=y0+1;
    const x=v=>pad.l+(v-x0)/Math.max(1,x1-x0)*(w-pad.l-pad.r),y=v=>h-pad.b-(v-y0)/(y1-y0)*(h-pad.t-pad.b);
    for(let i=0;i<=4;i++){const v=y0+(y1-y0)*i/4;s.append(node('line',{x1:pad.l,x2:w-pad.r,y1:y(v),y2:y(v),stroke:'var(--line)'}));s.append(node('text',{x:pad.l-8,y:y(v)+4,'text-anchor':'end'},compact(v)));}
    const ticks=Math.min(5,x1-x0+1);for(let i=0;i<ticks;i++){const t=Math.round(x0+(x1-x0)*i/Math.max(1,ticks-1));s.append(node('text',{x:x(t),y:h-17,'text-anchor':'middle'},String(t)));}
    s.append(node('text',{x:pad.l,y:12},unit));s.append(node('text',{x:w-pad.r,y:h-2,'text-anchor':'end'},'Turn'));
    series.forEach((row,i)=>{let d='',gap=true;row.points.forEach(p=>{if(p.y==null||!Number.isFinite(p.y)){gap=true;return;}d+=`${gap?'M':'L'}${x(p.x)} ${y(p.y)} `;gap=false;});s.append(node('path',{d,fill:'none',stroke:row.color||colors[i%colors.length],'stroke-width':2.2}));
      const point=row.points.find(p=>p.x===selected);if(point&&point.y!=null)s.append(node('circle',{cx:x(point.x),cy:y(point.y),r:4,fill:row.color||colors[i%colors.length]}));});
    if(selected>=x0&&selected<=x1)s.append(node('line',{x1:x(selected),x2:x(selected),y1:pad.t,y2:h-pad.b,stroke:'var(--muted)','stroke-dasharray':'3 4',opacity:.5}));
    s.addEventListener('click',event=>{const b=s.getBoundingClientRect(),px=(event.clientX-b.left)/b.width*w;onSelect(Math.max(x0,Math.min(x1,Math.round(x0+(px-pad.l)/(w-pad.l-pad.r)*(x1-x0)))));});
  }
  function butterfly(container,rows,{unit='',onSelect=()=>{}}={}){
    if(!rows.length){empty(container);return;}
    const {s,w,h}=svg(container,Math.max(170,rows.length*37+70),`Costs left and income right by industry, in ${unit}.`);
    const left=Math.min(120,w*.28),right=35,center=(w+left-right)/2,span=(w-left-right)/2,max=Math.max(1,...rows.flatMap(r=>[r.income,r.costs]));
    s.append(node('text',{x:center-10,y:18,'text-anchor':'end'},'Operating costs'));s.append(node('text',{x:center+10,y:18},'Operating income'));
    s.append(node('line',{x1:center,x2:center,y1:28,y2:h-26,stroke:'var(--line)'}));
    rows.forEach((r,i)=>{const y=40+i*37,a=r.costs/max*span,b=r.income/max*span;
      s.append(node('text',{x:0,y:y+15,class:'axis-label'},label(r.name)));
      for(const [x,width,color] of [[center-a,a,'var(--red)'],[center,b,'var(--green)']]){
        const bar=node('rect',{x,y,width:Math.max(0,width),height:20,fill:color,opacity:.7,class:'mark'});bar.append(node('title',{},`${r.name}: income ${fmt(r.income)}, costs ${fmt(r.costs)}, surplus ${fmt(r.income-r.costs)} ${unit}`));bar.addEventListener('click',()=>onSelect(r.name));s.append(bar);
      }
    });s.append(node('text',{x:center,y:h-6,'text-anchor':'middle'},`0 · ${unit}`));
  }
  const table=(headers,rows)=>`<div class="table-wrap"><table><thead><tr>${headers.map(h=>`<th>${esc(h)}</th>`).join('')}</tr></thead><tbody>${rows.join('')}</tbody></table></div>`;
  const cells=values=>'<tr>'+values.map((v,i)=>`<td${i?' class="numeric"':''}>${v}</td>`).join('')+'</tr>';
  const stat=(name,value,note='')=>`<div class="stat"><span>${esc(name)}</span><strong>${esc(value)}</strong><small>${esc(note)}</small></div>`;
  window.EconomicCharts={colors,sectorColors,esc,fmt,compact,label,node,svg,empty,legend,circle,line,butterfly,table,cells,stat};
})();
