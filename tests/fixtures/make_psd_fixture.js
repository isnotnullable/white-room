// SPDX-License-Identifier: MIT
// Makes from-ag-psd.psd, a file from a writer that is not ours, with the
// MIT-licensed ag-psd: npm i ag-psd@34.4.1 && node make_psd_fixture.js
const {writePsdBuffer}=require(__dirname+'/from-ag-psd.psd');
const fs=require('fs');
const W=64,H=48;
function px(w,h,r,g,b){const d=new Uint8ClampedArray(w*h*4);for(let i=0;i<w*h;i++){d.set([r,g,b,255],i*4)}return {width:w,height:h,data:d};}
const id='20953ddb-9391-11ec-b4f1-c15674f50bc4';
const white=px(W,H,255,255,255);
const psd={width:W,height:H,imageData:px(W,H,255,255,255),
 linkedFiles:[{id,name:'inner.png',type:'png ',data:new Uint8Array([137,80,78,71,13,10,26,10,1,2,3,4,5])}],
 children:[
  {name:'Paper',imageData:white,left:0,top:0},
  {name:'Smart',imageData:px(10,8,200,30,30),left:5,top:6,
   placedLayer:{id,placed:id,type:'raster',transform:[5,6,15,6,15,14,5,14],width:10,height:8}},
  {name:'Title',imageData:px(30,12,0,0,0),left:20,top:20,
   text:{text:'Hello\nbig World',transform:[2,0,0,2,20,30],
    style:{font:{name:'ArialMT'},fontSize:6,fillColor:{r:10,g:20,b:30}},
    styleRuns:[{length:6,style:{}},{length:3,style:{fauxBold:true,fillColor:{r:200,g:0,b:0}}},{length:6,style:{}}],
    paragraphStyle:{justification:'center'}}},
  {name:'Warped',imageData:px(5,5,0,0,0),left:1,top:1,text:{text:'Bent',transform:[1,0,0,1,1,5],warp:{style:'arc',value:30,rotate:'horizontal'},style:{font:{name:'ArialMT'},fontSize:5}}},
  {name:'Effects',imageData:px(8,8,0,120,0),left:40,top:30,effects:{
    dropShadow:[{enabled:true,useGlobalLight:false,angle:90,distance:{units:'Pixels',value:3},size:{units:'Pixels',value:2},opacity:0.5,blendMode:'multiply',color:{r:1,g:2,b:3}}],
    stroke:[{enabled:true,position:'inside',fillType:'color',size:{units:'Pixels',value:2},color:{r:255,g:0,b:255},opacity:1,blendMode:'normal'}],
    gradientOverlay:[{enabled:true,opacity:1,blendMode:'normal',type:'linear',gradient:{type:'solid',name:'g',smoothness:1,colorStops:[{color:{r:0,g:0,b:0},location:0,midpoint:0.5},{color:{r:255,g:255,b:255},location:1,midpoint:0.5}],opacityStops:[{opacity:1,location:0,midpoint:0.5},{opacity:1,location:1,midpoint:0.5}]}}]}},
  {name:'Balance',adjustment:{type:'color balance',shadows:{cyanRed:10,magentaGreen:-20,yellowBlue:30},midtones:{cyanRed:0,magentaGreen:0,yellowBlue:0},highlights:{cyanRed:0,magentaGreen:0,yellowBlue:0},preserveLuminosity:true},hidden:true},
  {name:'Vib',adjustment:{type:'vibrance',vibrance:40,saturation:-10},hidden:true},
  {name:'Exp',adjustment:{type:'exposure',exposure:0.5,offset:0.01,gamma:1.2},hidden:true},
  {name:'BW',adjustment:{type:'black & white',reds:40,yellows:60,greens:40,cyans:60,blues:20,magentas:80,useTint:false},hidden:true},
  {name:'Photo',adjustment:{type:'photo filter',color:{r:255,g:128,b:0},density:0.25,preserveLuminosity:true},hidden:true},
  {name:'Mixer',adjustment:{type:'channel mixer',monochrome:false,red:{red:80,green:20,blue:0,constant:5},green:{red:0,green:100,blue:0,constant:0},blue:{red:0,green:0,blue:100,constant:0},gray:{red:0,green:0,blue:0,constant:0}},hidden:true},
  {name:'Select',adjustment:{type:'selective color',mode:'absolute',reds:{c:10,m:-20,y:30,k:-40},yellows:{c:0,m:0,y:0,k:0},greens:{c:0,m:0,y:0,k:0},cyans:{c:0,m:0,y:0,k:0},blues:{c:0,m:0,y:0,k:0},magentas:{c:0,m:0,y:0,k:0},whites:{c:0,m:0,y:0,k:0},neutrals:{c:0,m:0,y:0,k:0},blacks:{c:0,m:0,y:0,k:5}},hidden:true},
  {name:'Grad',adjustment:{type:'gradient map',gradientType:'solid',smoothness:1,colorStops:[{color:{r:0,g:0,b:255},location:0,midpoint:0.5},{color:{r:255,g:255,b:0},location:1,midpoint:0.5}],opacityStops:[{opacity:1,location:0,midpoint:0.5},{opacity:1,location:1,midpoint:0.5}]},hidden:true},
 ]};
fs.writeFileSync(__dirname+'/from-ag-psd.psd',writePsdBuffer(psd,{noBackground:true}));
