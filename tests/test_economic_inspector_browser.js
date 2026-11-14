/* Real exported recording, offline, at desktop and phone widths. Always close Chrome. */
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {pathToFileURL}=require('node:url');

(async()=>{
  const report=process.env.INSPECTOR_REPORT;
  assert.ok(report&&fs.existsSync(report),'Set INSPECTOR_REPORT to an exported index.html');
  const screenshots=process.env.INSPECTOR_SCREENSHOTS||path.join(path.dirname(report),'qa');fs.mkdirSync(screenshots,{recursive:true});
  const browser=await chromium.launch({channel:'chrome',headless:true});
  try{
    for(const width of [1440,393,320]){
      const context=await browser.newContext({viewport:{width,height:1000},hasTouch:width<500,isMobile:width<500});
      const page=await context.newPage(),errors=[],companyRequests=[];
      page.on('pageerror',e=>errors.push(e.message));page.on('request',r=>{if(/companies\/\d+\.js/.test(r.url()))companyRequests.push(r.url());});
      await page.goto(pathToFileURL(path.resolve(report)).href);
      await page.waitForFunction(()=>window.EconomicInspector?.run?.turns.length===100);
      await page.getByRole('heading',{name:'Who pays whom',exact:true}).waitFor();
      assert.equal(companyRequests.length,0,'Overview must not load company histories');
      await page.locator('#flow-list button').first().click();assert.match(await page.locator('.readout').innerText(),/postings/);
      await page.locator('#aggregation').selectOption('range');
      await page.screenshot({path:path.join(screenshots,`money-${width}.png`),fullPage:width===1440});
      for(const name of ['Food journey','Debt & credit','Growth & prices','Turn timing']){
        await page.getByRole('button',{name,exact:true}).click();
        assert.equal(await page.locator('#error:visible').count(),0,name);
        assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth+1),false,`${name} overflows at ${width}`);
        if(name==='Growth & prices'){
          await page.locator('#price-good').selectOption('wood');assert.match(await page.locator('#price-readout').innerText(),/wood/);
          await page.locator('#price-geography').selectOption('current');
        }
        if(name==='Turn timing')assert.match(await page.locator('#content').innerText(),/Full game state and RNG match/);
      }
      await page.getByRole('button',{name:'Industry profits',exact:true}).click();
      await page.locator('[data-industry]').first().click();
      await page.locator('#company-detail h3').first().waitFor();
      assert.ok(companyRequests.length>=1);
      assert.match(await page.locator('#company-detail').innerText(),/Every recorded company turn/);
      await page.locator('[data-company-turn]').first().click();
      await page.getByRole('heading',{name:'Decisions and conditions at the time',exact:true}).waitFor();
      await page.locator('#selected-decision').scrollIntoViewIfNeeded();
      const firstTurn=await page.locator('#turn-label').innerText();
      assert.ok(+firstTurn>=1&&+firstTurn<=100);
      await page.screenshot({path:path.join(screenshots,`company-${width}.png`),fullPage:false});
      await page.getByRole('button',{name:'Food journey',exact:true}).click();
      await page.locator('#flow-chart').scrollIntoViewIfNeeded();
      await page.screenshot({path:path.join(screenshots,`food-${width}.png`),fullPage:false});
      await page.getByRole('button',{name:'Money flows',exact:true}).click();
      await page.locator('#currency').selectOption('USD');
      const options=await page.locator('#flow-kind option').evaluateAll(nodes=>nodes.map(n=>n.value));
      if(options.includes('tax'))await page.locator('#flow-kind').selectOption('tax');
      assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth+1),false,`Money overflows at ${width}`);
      const outside=await page.locator('#flow-chart svg text').evaluateAll(nodes=>nodes.filter(n=>{const r=n.getBoundingClientRect();return r.left<0||r.right>innerWidth+1;}).map(n=>n.textContent));
      assert.deepEqual(outside,[],`Flow labels clipped at ${width}`);
      assert.deepEqual(errors,[],`Browser errors at ${width}`);
      await context.close();console.log(`Offline 100-turn views, company lazy loading, controls and ${width}px layout passed`);
    }
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
