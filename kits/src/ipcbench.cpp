// ipcbench: cost of the synchronous Haiku IPC calls WebKit uses on its hot paths (microseconds per call).
#include <Application.h>
#include <Bitmap.h>
#include <View.h>
#include <Looper.h>
#include <Handler.h>
#include <MessageRunner.h>
#include <Messenger.h>
#include <Roster.h>
#include <Region.h>
#include <Shape.h>
#include <stdio.h>
#include <OS.h>
static double us(bigtime_t a, int n) { return (double)(system_time() - a) / n; }
class App : public BApplication { public: App() : BApplication("application/x-vnd.perfbench") {} };
int main() {
	App app; BLooper* lp = new BLooper("l"); lp->Run(); BHandler* h = new BHandler; lp->Lock(); lp->AddHandler(h); lp->Unlock();
	const int N = 3000; bigtime_t t;
	t = system_time(); for (int i = 0; i < N; i++) { BMessage* m = new BMessage('tmrf'); BMessageRunner* r = new BMessageRunner(BMessenger(h, lp), m, 1000000, 1); delete r; delete m; }
	printf("BMessageRunner create+delete: %.1f us\n", us(t, N));
	BMessage* m = new BMessage('tmrf'); BMessageRunner* r = new BMessageRunner(BMessenger(h, lp), m, 100000000, -1);
	t = system_time(); for (int i = 0; i < N; i++) r->GetInfo(NULL, NULL); printf("BMessageRunner::GetInfo: %.1f us\n", us(t, N));
	delete r;
	BBitmap* bm = new BBitmap(BRect(0, 0, 799, 599), B_RGBA32, true); BView* v = new BView(bm->Bounds(), "v", B_FOLLOW_NONE, B_WILL_DRAW); bm->AddChild(v); bm->Lock();
	v->SetHighColor(255, 0, 0);
	t = system_time(); for (int i = 0; i < N; i++) v->FillRect(BRect(i % 700, 10, i % 700 + 50, 60)); v->Sync(); printf("FillRect x N then one Sync: %.2f us per FillRect\n", us(t, N));
	t = system_time(); for (int i = 0; i < N; i++) { v->FillRect(BRect(10, 10, 60, 60)); v->Sync(); } printf("FillRect+Sync: %.1f us\n", us(t, N));
	t = system_time(); for (int i = 0; i < N; i++) { v->Sync(); } printf("Sync alone: %.1f us\n", us(t, N));
	t = system_time(); for (int i = 0; i < N; i++) { v->Transform(); } printf("BView::Transform (getCTM): %.1f us\n", us(t, N));
	t = system_time(); for (int i = 0; i < N; i++) { BRegion rg; v->GetClippingRegion(&rg); } printf("GetClippingRegion (clipBounds): %.1f us\n", us(t, N));
	t = system_time(); for (int i = 0; i < N; i++) { v->PushState(); v->PopState(); } printf("PushState+PopState: %.2f us\n", us(t, N));
	bm->Unlock();
	t = system_time(); for (int i = 0; i < 300; i++) { BBitmap* b = new BBitmap(BRect(0, 0, 399, 299), B_RGBA32, true); BView* vv = new BView(b->Bounds(), "v", B_FOLLOW_NONE, B_WILL_DRAW); b->AddChild(vv); delete b; } printf("offscreen BBitmap+BView create/delete 400x300: %.1f us\n", us(t, 300));
	t = system_time(); for (int i = 0; i < 300; i++) { BBitmap* b = new BBitmap(BRect(0, 0, 399, 299), B_RGBA32); delete b; } printf("plain BBitmap 400x300 create/delete: %.1f us\n", us(t, 300));
	t = system_time(); for (int i = 0; i < N; i++) { be_roster->IsRunning("application/x-vnd.perfbench"); } printf("BRoster::IsRunning: %.1f us\n", us(t, N));
	app_info ai; t = system_time(); for (int i = 0; i < N; i++) { be_app->GetAppInfo(&ai); } printf("be_app->GetAppInfo (WTFLogAlways cost part 1): %.1f us\n", us(t, N));
	t = system_time(); for (int i = 0; i < N; i++) { BMessenger mm("application/x-vnd.ml-BeDCApp"); mm.IsValid(); } printf("BMessenger(signature) lookup (BeDC, absent): %.1f us\n", us(t, N));
	return 0;
}
