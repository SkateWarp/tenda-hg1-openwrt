'use strict';
const fs = require('fs'), path = require('path');
const {chromium} = require(process.env.HG1_PLAYWRIGHT_MODULE);
(async () => {
  const output=process.env.HG1_LUCI_OUTPUT, base=process.env.HG1_LUCI_URL;
  const report={status:'RUNNING',checks:[],javascript_errors:[],scope:'Exact UI14 rootfs on a separate Malta kernel. Actual authenticated RPC and unavailable factory read; explicit synthetic saved identity only for placeholder checks. No HG1 hardware emulation.'};
  const browser=await chromium.launch({executablePath:process.env.HG1_BROWSER,headless:true,args:['--no-sandbox','--disable-dev-shm-usage']});
  const context=await browser.newContext({ignoreHTTPSErrors:true,viewport:{width:1366,height:1000}}),page=await context.newPage();
  page.setDefaultTimeout(60000);page.on('pageerror',e=>report.javascript_errors.push(String(e)));
  const check=(name,pass)=>{report.checks.push({name,pass:!!pass});if(!pass)throw Error(name);};
  const url=base+'/cgi-bin/luci/admin/gpon/optics';
  async function open(){await page.goto(url,{waitUntil:'domcontentloaded',timeout:120000});await page.locator('#cbi-gpon').waitFor();await page.waitForFunction(()=>!document.querySelector('#view .spinning'));}
  try {
    await page.goto(url,{waitUntil:'domcontentloaded',timeout:120000});
    await Promise.race([page.locator('#cbi-gpon').waitFor({state:'visible'}),page.locator('input[name="luci_password"]').waitFor({state:'visible'})]);
    if(!await page.locator('#cbi-gpon').isVisible()){
      if(await page.locator('input[name="luci_username"]').isVisible())await page.locator('input[name="luci_username"]').fill('root');
      await page.locator('input[name="luci_password"]').fill('');
      await page.getByRole('button',{name:'Log in',exact:true}).click();
    }
    await page.locator('#cbi-gpon').waitFor();
    const sid=await page.evaluate(()=>L.env.sessionid);
    const rpc=async(session,object,method,args={})=>(await(await page.request.post(base+'/ubus',{data:{jsonrpc:'2.0',id:1,method:'call',params:[session,object,method,args]}})).json());
    const actual=await rpc(sid,'hg1','identity_defaults');
    check('Installed RPC reports unavailable saved identity and real firmware fallback',actual.result?.[0]===0&&actual.result[1]?.available===false&&actual.result[1]?.values?.sw_ver1==='OWRT-17e9e83');
    const denied=await rpc('0'.repeat(32),'hg1','identity_defaults');
    check('Unauthenticated saved-default RPC is denied',denied.error?.code===-32002||denied.result?.[0]===6);
    const fixture={schema:1,available:true,values:{sn:'TEST01234567',vendor_id:'TEST',hw_ver:'SAVED-HW',model:'SAVED-MODEL',product_code:'1',loid:'SAVED-LOID',sw_ver1:'OWRT-17e9e83',sw_ver2:'OWRT-17e9e83',mac:'02:00:00:12:34:56'},secrets:{ploam_passwd:true,loid_passwd:true}};
    let defaultsCalls=0,statusCalls=0;
    await page.route(/\/ubus(?:[/?]|$)/,async route=>{
      const data=route.request().postDataJSON(),requests=Array.isArray(data)?data:[data];
      const relevant=requests.filter(r=>r?.method==='call'&&r.params?.[1]==='hg1');
      if(!relevant.length)return route.continue();
      const response=await route.fetch(),body=await response.json();
      for(const answer of Array.isArray(body)?body:[body]){
        const req=relevant.find(r=>r.id===answer.id);if(!req||answer.result?.[0]!==0)continue;
        if(req.params[2]==='identity_defaults'){defaultsCalls++;answer.result[1]=fixture;}
        if(req.params[2]==='status')statusCalls++;
      }
      await route.fulfill({response,json:body});
    });
    await open();
    const fields=[['GPON serial number','sn','ME 256'],['LOID','loid','attribute 10'],['OMCI vendor ID','vendor_id','attribute 1'],['Hardware version','hw_ver','attribute 2'],['Equipment ID','model','ME 257'],['Software version 0','sw_ver1','ME 7'],['Software version 1','sw_ver2','instance 1'],['Product code','product_code','attribute 3'],['LAN MAC address','mac','ME 134']];
    for(const [label,key,help] of fields){
      const field=page.getByLabel(label,{exact:true});
      check(label+' renders the saved fallback as placeholder',await field.getAttribute('placeholder')===fixture.values[key]);
      check(label+' identifies the affected ME or local setting',(await field.locator('xpath=ancestor::div[contains(@class,"cbi-value")][1]').innerText()).includes(help));
    }
    check('Existing hardware override remains a normal form value',await page.getByLabel('Hardware version',{exact:true}).inputValue()==='USER-HW');
    check('Empty software field remains empty despite its placeholder',await page.getByLabel('Software version 0',{exact:true}).inputValue()==='');
    check('Password placeholder reports presence without exposing a saved password',await page.getByLabel('LOID password',{exact:true}).getAttribute('placeholder')==='Saved password');
    const ploamText=await page.getByLabel('PLOAM password source',{exact:true}).locator('xpath=ancestor::div[contains(@class,"cbi-value")][1]').innerText();
    check('PLOAM help explains that authentication is outside OMCI',ploamText.includes('outside the OMCI MIB'));
    await page.waitForTimeout(22000);
    check('Recurring status polls do not reread saved factory defaults',defaultsCalls===1&&statusCalls>=2);
    await page.getByLabel('Product code',{exact:true}).fill('7');
    const applied=page.evaluate(()=>new Promise(resolve=>document.addEventListener('uci-applied',()=>resolve(true),{once:true})));
    await page.locator('.cbi-button-apply').click();
    check('LuCI confirms the apply transaction',await applied===true);
    await page.waitForFunction(()=>document.body && !document.body.classList.contains('modal-overlay-active'),{},{timeout:60000});
    await open();
    const config=await rpc(sid,'uci','get',{config:'gpon',section:'identity'}),values=config.result?.[1]?.values;
    check('LuCI saves the explicit product override',values?.product_code==='7');
    check('Saving does not materialize placeholder serial/software/LOID values',!values?.sn&&!values?.sw_ver1&&!values?.sw_ver2&&!values?.loid);
    check('Saving retains the existing hardware override',values?.hw_ver==='USER-HW');
    await page.evaluate(()=>{const note=document.createElement('div');note.textContent='Synthetic saved identity · QEMU userspace · no optical hardware';note.style.cssText='padding:12px;background:#fff4cc;color:#382f14;text-align:center';document.querySelector('#view').prepend(note);});
    await page.screenshot({path:path.join(output,'identity-defaults-synthetic.png'),fullPage:true});
    await page.setViewportSize({width:390,height:844});await open();
    check('Identity form fits a narrow screen',await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1));
    check('No browser JavaScript exceptions',report.javascript_errors.length===0);
    report.status='PASS';
  } catch(e){report.status='FAIL';report.error=String(e);await page.screenshot({path:path.join(output,'failure.png'),fullPage:true}).catch(()=>{});process.exitCode=1;}
  finally {fs.writeFileSync(path.join(output,'browser.json'),JSON.stringify(report,null,2)+'\n');await browser.close();}
  console.log(JSON.stringify(report,null,2));
})();
