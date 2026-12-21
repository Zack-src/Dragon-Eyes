import {Button} from "../ui/Button";
import {TextField} from "../ui/TextField";

const RETOUR = "flex border border-black px-4 text-black hover:bg-gray";

export function Edit({save}) {
    return (
        <form>
            <button onClick={save}>Enregistrer</button>
            <button className={RETOUR}>Retour</button>
            <input type="email" />
            <input type="checkbox" />
            <textarea />
            <TextField />
            <Button>Annuler</Button>
        </form>
    );
}
