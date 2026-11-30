package org.sandboxer.collection;

import android.content.Intent;
import android.view.KeyEvent;
import android.view.MenuItem;
import android.widget.LinearLayout;
import android.widget.PopupMenu;

import org.sandboxer.demo.SandboxerActivity;

public abstract class CollectionActivity extends SandboxerActivity {
    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getKeyCode() != KeyEvent.KEYCODE_BACK) return super.dispatchKeyEvent(event);
        // SDL's focused surface consumes legacy Back key events as game input.
        if (event.getAction() == KeyEvent.ACTION_UP && !event.isCanceled() && !isFinishing()) {
            superOnBackPressed();
        }
        return true;
    }

    @Override
    protected final String[] getArguments() {
        return new String[]{simulationId()};
    }

    @Override
    protected final void addSimulationSelector(LinearLayout row) {
        button(row, "Simulation", anchor -> {
            PopupMenu menu = new PopupMenu(this, anchor);
            addChoice(menu, "Sable et eau", PixelsActivity.class);
            addChoice(menu, "Vases communicants", VasesActivity.class);
            addChoice(menu, "Margolus", MargolusActivity.class);
            menu.show();
        });
    }

    private void addChoice(PopupMenu menu, String name, Class<? extends CollectionActivity> target) {
        MenuItem item = menu.getMenu().add(name);
        item.setCheckable(true);
        item.setChecked(getClass() == target);
        item.setOnMenuItemClickListener(choice -> {
            if (!isFinishing() && getClass() != target) {
                // The new simulation becomes the root of the collection task.
                Intent open = new Intent(this, target);
                open.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
                startActivity(open);
                finish();
            }
            return true;
        });
    }
}
