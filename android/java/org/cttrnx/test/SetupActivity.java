package org.cttrnx.test;

import android.app.Activity;
import android.os.Bundle;

/**
 * PLACEHOLDER for work item 2 (in-app import); it does nothing yet.
 *
 * When that work lands, this activity is the setup screen: a document
 * picker for the player's own disc image, the picked file copied into app
 * storage (the extractor's setup core works on paths, not streams), then
 * verify + install through the JNI bridge to extractor/src/setup_core.cpp,
 * with progress and errors shown here. Only once the game folder checks
 * out does it start CttrActivity. The shape follows the sibling ports'
 * setup screens; the verifying core is this port's own and already runs
 * in-app on Switch (switch/first_run.cpp).
 *
 * It is declared in the manifest so the shell skeleton is complete, but
 * nothing starts it and it is not exported.
 */
public class SetupActivity extends Activity {

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // Work item 2 builds the real setup screen here.
    }
}
