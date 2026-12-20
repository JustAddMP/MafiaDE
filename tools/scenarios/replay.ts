if (process.argv.length === 2) {
  const row = (t:number,id:number,key:string,seat=0,seated=1) =>
    [t,"PR","id="+id,"veh="+key,"seat="+seat,"seated="+seated].join(" ")+"\n";
  const a = row(1,1,"A"), b = row(2,1,"B");
  assert.equal(replay(a+b).transfers,1);
  assert.equal(replay(a+b+a).stale,1);
  assert.equal(replay(a+row(2,1,"nil")).wrong,1);
  assert.equal(replay(a+row(2,1,"nil",0,0)).wrong,0);
  const rival = row(1,2,"A");
  assert.deepEqual(replay(a+rival).conflicts,replay(rival+a).conflicts);
  assert.deepEqual(replay(a+rival).conflicts,["A 0 1/2 both seated"]);
  assert.equal(replay(a+row(1,2,"A",1)).conflicts.length,0);
  assert.equal(replay(a+row(2,2,"A")).conflicts.length,0);
  assert.throws(() => replay(""));
  assert.throws(() => replay("1 PR bad"));
  console.log("10 scenario checks passed");
} else {
  for (const path of process.argv.slice(2)) {
    const result = replay(readFileSync(path,"utf8"));
    console.log(path, JSON.stringify(result));
    if (result.conflicts.length || result.wrong || result.stale) process.exitCode = 1;
  }
}
