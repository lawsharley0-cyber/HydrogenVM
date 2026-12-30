.class Ltest/Tasks; 1
.implements Ljava/lang/Runnable;
.field stage:I 2
.method check(I)V 0x109
.end method

.method <init>()V 0x10001
.registers 1
.outs 1
invoke-direct Ljava/lang/Object;-><init>()V, v0
return-void
.end method

.method make(I)Ltest/Tasks; 9
.registers 2
.outs 1
new-instance v0, Ltest/Tasks;
invoke-direct Ltest/Tasks;-><init>()V, v0
iput v1, v0, Ltest/Tasks;->stage:I
return-object v0
.end method

.method run()V 1
.registers 2
.outs 1
iget v0, v1, Ltest/Tasks;->stage:I
invoke-static Ltest/Tasks;->check(I)V, v0
return-void
.end method

.method onCreate(Landroid/os/Bundle;)V 1
.registers 8
.outs 4
new-instance v0, Landroid/os/Handler;
invoke-direct Landroid/os/Handler;-><init>()V, v0
const/4 v1, 5
invoke-static Ltest/Tasks;->make(I)Ltest/Tasks;, v1
move-result-object v1
const-wide/16 v2, 120
invoke-virtual Landroid/os/Handler;->postDelayed(Ljava/lang/Runnable;J)Z, v0, v1, v2, v3
const/4 v1, 4
invoke-static Ltest/Tasks;->make(I)Ltest/Tasks;, v1
move-result-object v1
const-wide/16 v2, 40
invoke-virtual Landroid/os/Handler;->postDelayed(Ljava/lang/Runnable;J)Z, v0, v1, v2, v3
const/4 v1, 3
invoke-static Ltest/Tasks;->make(I)Ltest/Tasks;, v1
move-result-object v1
invoke-virtual Landroid/os/Handler;->post(Ljava/lang/Runnable;)Z, v0, v1
invoke-static Ljava/util/concurrent/Executors;->newSingleThreadExecutor()Ljava/util/concurrent/ExecutorService;
move-result-object v0
const/4 v1, 1
invoke-static Ltest/Tasks;->make(I)Ltest/Tasks;, v1
move-result-object v1
invoke-interface Ljava/util/concurrent/ExecutorService;->submit(Ljava/lang/Runnable;)Ljava/util/concurrent/Future;, v0, v1
move-result-object v1
invoke-interface Ljava/util/concurrent/Future;->get()Ljava/lang/Object;, v1
const/4 v1, 2
invoke-static Ltest/Tasks;->check(I)V, v1
return-void
.end method
