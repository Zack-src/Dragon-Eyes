public partial class Program
{
    public static void Main(string[] args)
    {
        new Program().Run(args.Length);
    }

    private void Run(int count)
    {
        db.Query("SELECT * FROM users WHERE id = @id", count);
        if (count > 2)
        {
            Log($"{count} arguments");
        }
        else if (count > 1)
        {
            Log("deux");
        }
    }

    // Une classe partielle peut l'appeler depuis un autre fichier.
    private void Elsewhere() {}

    private void Log(string text)
    {
        Console.WriteLine(text);
    }
}
