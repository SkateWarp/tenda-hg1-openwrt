/* Explicit capabilities for the qualification image. Keep the user's original
 * pages/assets in the package; expose only backend operations that exist. */
(() => {
  const allowed = new Set(['status-device', 'svc-telemetry', 'diag', 'about-zeravla']);
  window.ONT_PAGES = window.ONT_PAGES.filter(p => allowed.has(p.id));
  const status = ONT_PAGES.find(p => p.id === 'status-device');
  status.desc = 'Experimental OpenWrt HG1 build. Optical startup uses this unit’s factory calibration. Measurements appear after successful sampling. Settings use persistent storage. This build still requires testing on the HG1.';
  ONT_PAGES.push({id:'openwrt-calibration',cat:'status',title:'HG1 optical adaptation',role:'user',poll:5000,
    desc:'Shows this unit’s calibration, optical startup and current measurements. If supervision detects a fault, activation stops. Hardware testing is still pending.',
    sections:[{kind:'status',title:'Factory calibration and runtime',group:'calibration',fields:[
      {label:'Validated status report',path:'summary_available',fmt:'bool'},
      {label:'Stage',path:'stage'},{label:'Reason',path:'reason'},
      {label:'Factory plan valid',path:'plan_valid',fmt:'bool'},
      {label:'Digital profile staged',path:'digital_profile_staged',fmt:'bool'},
      {label:'Optical calibration applied',path:'optical_calibration_applied',fmt:'bool'},
      {label:'Hardware qualified',path:'hardware_qualified',fmt:'bool'},
      {label:'Activation available',path:'activation_supported',fmt:'bool'}]},
      {kind:'status',title:'Kernel guards and cached state',group:'calibration',fields:[
      {label:'GPON hold requested',path:'gpon_hold',fmt:'bool'},
      {label:'Laser off requested',path:'laser_off',fmt:'bool'},
      {label:'Skip optical setup requested',path:'skip_bosa',fmt:'bool'},
      {label:'Driver ready',path:'driver_ready',fmt:'bool'},
      {label:'Activation ready (driver)',path:'activation_ready',fmt:'bool'},
      {label:'Initialization error',path:'init_error'},
      {label:'ONU state (1–7)',path:'state_raw'},
      {label:'Cached LOS',path:'los',fmt:'bool'}]}]});
  ONT_PAGES.push({id:'openwrt-storage',cat:'status',title:'Configuration storage',role:'user',poll:5000,
    sections:[{kind:'status',title:'Saved settings',group:'system',fields:[
      {label:'Persistent storage mounted and writable',path:'configuration_persistent',fmt:'bool'}]}]});
  ONT_PAGES.push({id:'openwrt-network', cat:'lan', title:'OpenWrt network', role:'admin',
    desc:'Settings are saved in persistent storage when it is available. Changing the LAN address may interrupt this session.',
    sections:[{kind:'form', title:'LAN', save:true, fields:[
      {label:'IP address',key:'lan.ip',type:'text',validate:'ipv4-unicast',required:true},
      {label:'Subnet mask',key:'lan.mask',type:'text',validate:'ipv4-mask',required:true},
      {label:'Hostname',key:'system.hostname',type:'text',required:true}]}]});
  ONT_PAGES.push({id:'openwrt-wan',cat:'wan',title:'OpenWrt WAN',role:'admin',
    desc:'Configure routed Internet access or transparent forwarding of service VLANs. Internet access requires successful GPON registration and the correct service settings.',
    sections:[{kind:'form',title:'Operating mode',save:true,fields:[
      {label:'Mode',key:'hg1.mode',type:'select',options:[['router','Router (PPPoE / DHCP, NAT and firewall)'],['passthrough','Transparent GPON to Ethernet (all service VLANs)']]},
      {label:'Router acceleration',key:'hg1.acceleration',type:'select',options:[['off','Normal processing'],['software','Software flow offload'],['hardware','RTL9602C hardware NAT (experimental)']]}]},
      {kind:'form',title:'Routed WAN (NAT and firewall)',save:true,fields:[
      {label:'Protocol',key:'wan.mode',type:'select',options:[['none','Disabled'],['dhcp','DHCP'],['pppoe','PPPoE']]},
      {label:'Service VLAN (0 means untagged)',key:'wan.vlan',type:'text',placeholder:'0'},
      {label:'MTU (576–1492)',key:'wan.mtu',type:'text',placeholder:'1492'},
      {label:'IPv6',key:'wan.ipv6',type:'select',options:[['auto','Automatic prefix delegation'],['0','Disabled']]},
      {label:'PPPoE username',key:'wan.username',type:'text'},
      {label:'PPPoE password',key:'wan.password',type:'password'}]}]});
  const login = document.getElementById('login');
  if(login){const n=document.createElement('p');n.className='note';n.textContent='OpenWrt qualification port: use the root password (admin is an alias). An empty or locked root account cannot log in. Flash writes are disabled.';login.appendChild(n);}
})();
