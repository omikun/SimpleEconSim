/* Real local recordings; desktop/phone interactions and lazy social histories. */
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {pathToFileURL}=require('node:url');

(async()=>{
  const report=process.env.INSPECTOR_REPORT;
  assert.ok(report&&fs.existsSync(report),'Set INSPECTOR_REPORT to the expanded offline inspector');
  const turns=+(process.env.INSPECTOR_EXPECT_TURNS||100);
  const screenshots=process.env.INSPECTOR_SCREENSHOTS||'/private/tmp/inspector-society-qa';
  fs.mkdirSync(screenshots,{recursive:true});
  const browser=await chromium.launch({channel:'chrome',headless:true});
  try{
    for(const width of [1440,393,320]){
      const context=await browser.newContext({viewport:{width,height:1000},hasTouch:width<500,isMobile:width<500});
      const page=await context.newPage(),errors=[],requests=[];
      page.on('pageerror',e=>errors.push(e.message));
      page.on('request',r=>{if(/\/(society|lineages)\/\d+\.js/.test(r.url()))requests.push(r.url());});
      const waitHeading=async text=>{await page.getByRole('heading',{name:text,exact:true}).waitFor();assert.equal(await page.locator('#error:visible').count(),0);};
      const noOverflow=async view=>assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth+1),false,`${view} overflows ${width}px`);
      await page.goto(pathToFileURL(path.resolve(report)).href);
      await page.waitForFunction(n=>window.EconomicInspector?.run?.turns.length===n,turns);
      assert.equal(requests.length,0,'No individual histories on overview load');
      await page.getByRole('button',{name:'Money supply',exact:true}).click();
      await waitHeading('Money supply: the total and who holds it');
      assert.equal(requests.filter(u=>u.includes('/society/')).length,1,'Only selected-turn people are loaded');
      const totals=await page.evaluate(()=>{
        const {run,state}=window.EconomicInspector,key=Object.keys(window.EconomicInspectorData.society)[0];
        const money=run.turns.find(t=>t.turn===state.turn).snapshot.society.money[state.currency];
        const holders=window.EconomicInspectorData.society[key].holders;
        return {sum:holders.reduce((n,p)=>n+(p.accounts[state.currency]?.liquid||0),0),total:money.domestic,
          sectors:Object.values(money.sectors).reduce((a,b)=>a+b,0)};
      });
      assert.ok(Math.abs(totals.sum-totals.total)<1e-6);assert.ok(Math.abs(totals.sectors-totals.total)<1e-6);
      await page.locator('#holder-sector').selectOption('agents');await waitHeading('Money supply: the total and who holds it');
      await noOverflow('Supply');await page.screenshot({path:path.join(screenshots,`supply-${width}.png`),fullPage:width===1440});
      await page.getByRole('button',{name:'Income & wealth',exact:true}).click();await waitHeading('Income, wealth and debt distribution');
      for(const metric of ['liquid','debt','earned','net']){
        await page.locator('#distribution-metric').selectOption(metric);await waitHeading('Income, wealth and debt distribution');
        assert.ok(await page.locator('#percentile-chart svg').count());
      }
      await page.locator('[data-person]').first().click();await waitHeading('Income, wealth and debt distribution');
      assert.match(await page.locator('#person-detail').innerText(),/Recorded earned receipts/);
      await noOverflow('Distribution');await page.screenshot({path:path.join(screenshots,`distribution-${width}.png`),fullPage:width===1440});
      await page.locator('#person-family').click();await waitHeading('Wealth and lineage: who is the big dog?');
      assert.ok(requests.some(u=>u.includes('/lineages/')),'Family histories loaded on selection');
      await page.locator('[data-family]').first().click();await waitHeading('Wealth and lineage: who is the big dog?');
      assert.ok(await page.locator('#family-chart svg').count());
      await noOverflow('Lineage');await page.screenshot({path:path.join(screenshots,`lineage-${width}.png`),fullPage:width===1440});
      await page.getByRole('button',{name:'Hunger',exact:true}).click();await waitHeading('Hunger: who misses meals, and what happened');
      await page.locator('[data-hunger-reason]').first().click();await waitHeading('Hunger: who misses meals, and what happened');
      assert.notEqual(await page.locator('#hunger-reason').inputValue(),'all');
      await page.locator('#hunger-reason').selectOption('all');await waitHeading('Hunger: who misses meals, and what happened');
      await page.locator('#hunger-filter').selectOption('all');await waitHeading('Hunger: who misses meals, and what happened');
      await page.locator('[data-person]').first().click();await waitHeading('Hunger: who misses meals, and what happened');
      assert.match(await page.locator('#hunger-evidence').innerText(),/At the meal and market/);
      await noOverflow('Hunger');await page.screenshot({path:path.join(screenshots,`hunger-${width}.png`),fullPage:width===1440});
      await page.getByRole('button',{name:'Unrest',exact:true}).click();await waitHeading('Unrest energy and the stage actually reached');
      const tiles=await page.locator('#unrest-tile option').evaluateAll(nodes=>nodes.map(n=>n.value));
      if(tiles.length>1){await page.locator('#unrest-tile').selectOption(tiles[1]);await waitHeading('Unrest energy and the stage actually reached');}
      assert.match(await page.locator('#content').innerText(),/Source grievance scores/);
      await noOverflow('Unrest');await page.screenshot({path:path.join(screenshots,`unrest-${width}.png`),fullPage:width===1440});
      if(turns>=6){
        for(const turn of [1,2,3,4,5,6]){
          await page.evaluate(turn=>window.EconomicInspector.change({turn}),turn);
          await waitHeading('Unrest energy and the stage actually reached');
        }
        assert.ok(await page.evaluate(()=>Object.keys(window.EconomicInspectorData.society).length+Object.keys(window.EconomicInspectorData.lineages).length<=2),'Detail memory stays bounded');
      }
      if(turns===100){
        await page.goto(pathToFileURL(path.resolve(report)).href+'#view=hunger&turn=100&person=202');
        await waitHeading('Hunger: who misses meals, and what happened');
        assert.match(await page.locator('#hunger-person h3').first().innerText(),/#202/,'Person links select the requested person');
      }
      assert.deepEqual(errors,[]);await context.close();
      console.log(`Expanded ${turns}-turn inspector: supply, inequality, hunger, unrest and lineage passed at ${width}px`);
    }
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
