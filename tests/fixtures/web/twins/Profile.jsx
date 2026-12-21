export function Profile({user}) {
    return (
        <form>
            <fieldset><legend>Compte</legend><label>Nom<output>{user.name}</output></label></fieldset>
            <fieldset><legend>Contact</legend><label>Adresse<output>{user.mail}</output></label></fieldset>
        </form>
    );
}
